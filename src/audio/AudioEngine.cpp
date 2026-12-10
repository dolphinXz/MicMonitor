// WASAPI IID/CLSID symbols are instantiated locally for MinGW compatibility.
#define INITGUID

#include "audio/AudioEngine.h"

#include "audio/AudioFormat.h"
#include "audio/DriftController.h"
#include "audio/FormatConverter.h"
#include "audio/RingBuffer.h"
#include "audio/SampleConversion.h"
#include "audio/WaveFormatUtil.h"
#include "util/HResult.h"
#include "util/Mmcss.h"
#include "util/Text.h"

#include <mmdeviceapi.h> // PROPERTYKEY base types used by the PKEY headers
#include <Functiondiscoverykeys_devpkey.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmreg.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <limits>
#include <thread>
#include <vector>

namespace micmonitor {
namespace {

using Microsoft::WRL::ComPtr;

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

size_t NextPowerOfTwo(size_t value)
{
    size_t result = 1;
    while (result < value) {
        result <<= 1;
    }
    return result;
}

REFERENCE_TIME MillisecondsToRefTime(int milliseconds)
{
    if (milliseconds < 1) {
        milliseconds = 1;
    }
    return static_cast<REFERENCE_TIME>(milliseconds) * 10000;
}

struct SharedStreamInfo {
    bool usedAudioClient3 = false;
    UINT32 periodFrames = 0; // engine period, 0 when unknown (fallback path)
    UINT32 bufferFrames = 0;
};

// Opens a shared-mode, event-driven stream. Prefers IAudioClient3 low-latency
// shared streams and falls back to IAudioClient when the interface, the period
// query, or InitializeSharedAudioStream is unavailable for this endpoint.
HRESULT InitializeSharedStream(IAudioClient3* client3, IAudioClient* client,
                               DWORD streamFlags, int fallbackBufferMs,
                               int preferredPeriodMs, const WAVEFORMATEX* mixFormat,
                               SharedStreamInfo& info)
{
    info = SharedStreamInfo{};
    if (client == nullptr || mixFormat == nullptr) {
        return E_POINTER;
    }

    if (client3 != nullptr) {
        UINT32 defaultPeriod = 0;
        UINT32 fundamentalPeriod = 0;
        UINT32 minPeriod = 0;
        UINT32 maxPeriod = 0;
        HRESULT hr = client3->GetSharedModeEnginePeriod(
            mixFormat, &defaultPeriod, &fundamentalPeriod, &minPeriod, &maxPeriod);
        if (SUCCEEDED(hr)) {
            // Default to the shortest period the endpoint offers.
            UINT32 period = minPeriod > 0 ? minPeriod : defaultPeriod;
            if (preferredPeriodMs > 0) {
                UINT64 requested = static_cast<UINT64>(mixFormat->nSamplesPerSec) *
                                   static_cast<UINT64>(preferredPeriodMs) / 1000;
                if (requested < minPeriod) {
                    requested = minPeriod;
                }
                if (requested > maxPeriod) {
                    requested = maxPeriod;
                }
                if (fundamentalPeriod > 0) {
                    requested = (requested / fundamentalPeriod) * fundamentalPeriod;
                }
                if (requested < minPeriod) {
                    requested = minPeriod;
                }
                if (requested > 0) {
                    period = static_cast<UINT32>(requested);
                }
            }

            hr = client3->InitializeSharedAudioStream(streamFlags, period, mixFormat,
                                                      nullptr);
            if (SUCCEEDED(hr)) {
                info.usedAudioClient3 = true;
                info.periodFrames = period;

                WAVEFORMATEX* currentFormat = nullptr;
                UINT32 currentPeriod = 0;
                if (SUCCEEDED(client3->GetCurrentSharedModeEnginePeriod(
                        &currentFormat, &currentPeriod))) {
                    if (currentFormat != nullptr) {
                        ::CoTaskMemFree(currentFormat);
                    }
                    if (currentPeriod > 0) {
                        info.periodFrames = currentPeriod;
                    }
                }
                hr = client->GetBufferSize(&info.bufferFrames);
                return hr;
            }
        }
        // Fall through: the endpoint does not support the low-latency path
        // with this format.
    }

    HRESULT hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, streamFlags,
                                    MillisecondsToRefTime(fallbackBufferMs), 0,
                                    mixFormat, nullptr);
    if (FAILED(hr)) {
        return hr;
    }
    info.usedAudioClient3 = false;
    info.periodFrames = 0;
    return client->GetBufferSize(&info.bufferFrames);
}

struct ExclusiveFormatChoice {
    WAVEFORMATEX format{};
    AudioFormat info{};
    bool valid = false;
};

REFERENCE_TIME ChooseExclusivePeriod(IAudioClient* client, bool preferMinimum)
{
    REFERENCE_TIME defaultPeriod = 0;
    REFERENCE_TIME minPeriod = 0;
    client->GetDevicePeriod(&defaultPeriod, &minPeriod);
    // The minimum exclusive period works for rendering on Realtek but its
    // exclusive capture path overlaps packets, so capture prefers the default.
    REFERENCE_TIME period = 0;
    if (preferMinimum && minPeriod > 0) {
        period = minPeriod;
    } else {
        period = defaultPeriod > 0 ? defaultPeriod : minPeriod;
    }
    if (period <= 0) {
        period = 100000; // 10 ms fallback
    }
    return period;
}

// Opens an exclusive event-driven stream for an exact format. WASAPI requires
// hnsBufferDuration == hnsPeriodicity in this mode; an unaligned duration is
// retried on a fresh client with the aligned frame count from GetBufferSize().
HRESULT ActivateExclusiveClientWithFormat(IMMDevice* device,
                                          const WAVEFORMATEX& format,
                                          bool preferMinimumPeriod,
                                          ComPtr<IAudioClient>& outClient)
{
    outClient.Reset();

    ComPtr<IAudioClient> client;
    HRESULT hr = device->Activate(
        IID_IAudioClient, CLSCTX_ALL, nullptr,
        reinterpret_cast<void**>(client.ReleaseAndGetAddressOf()));
    if (FAILED(hr) || client == nullptr) {
        return FAILED(hr) ? hr : E_POINTER;
    }

    const REFERENCE_TIME period =
        ChooseExclusivePeriod(client.Get(), preferMinimumPeriod);
    hr = client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,
                            AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, period,
                            &format, nullptr);
    if (hr == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
        UINT32 alignedFrames = 0;
        client->GetBufferSize(&alignedFrames);
        if (alignedFrames == 0 || format.nSamplesPerSec == 0) {
            return hr;
        }

        const REFERENCE_TIME aligned = static_cast<REFERENCE_TIME>(
            (static_cast<uint64_t>(alignedFrames) * 10000000ull) /
            format.nSamplesPerSec);

        client.Reset();
        hr = device->Activate(
            IID_IAudioClient, CLSCTX_ALL, nullptr,
            reinterpret_cast<void**>(client.ReleaseAndGetAddressOf()));
        if (FAILED(hr) || client == nullptr) {
            return FAILED(hr) ? hr : E_POINTER;
        }
        hr = client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE,
                                AUDCLNT_STREAMFLAGS_EVENTCALLBACK, aligned,
                                aligned, &format, nullptr);
    }

    if (FAILED(hr)) {
        return hr;
    }
    outClient = client;
    return S_OK;
}

// Tries exclusive formats in descending quality and keeps the first stream
// that actually opens. IsFormatSupported alone is not trustworthy here: some
// drivers report S_OK for PCM24 yet reject it during Initialize.
HRESULT TryOpenExclusiveStream(IMMDevice* device, bool preferMinimumPeriod,
                               ComPtr<IAudioClient>& outClient,
                               ExclusiveFormatChoice& chosen)
{
    outClient.Reset();
    chosen = ExclusiveFormatChoice{};

    ComPtr<IAudioClient> probe;
    HRESULT hr = device->Activate(
        IID_IAudioClient, CLSCTX_ALL, nullptr,
        reinterpret_cast<void**>(probe.ReleaseAndGetAddressOf()));
    if (FAILED(hr) || probe == nullptr) {
        return FAILED(hr) ? hr : E_POINTER;
    }

    WAVEFORMATEX* mix = nullptr;
    hr = probe->GetMixFormat(&mix);
    if (FAILED(hr) || mix == nullptr) {
        return FAILED(hr) ? hr : E_POINTER;
    }

    struct Candidate {
        SampleEncoding encoding;
        WORD tag;
        int bits;
    };
    // PCM16 first: it is the format consumer drivers reliably accept in
    // exclusive mode, and trying unsupported formats first makes startup slow.
    const Candidate candidates[] = {
        {SampleEncoding::Pcm16, WAVE_FORMAT_PCM, 16},
        {SampleEncoding::Pcm24, WAVE_FORMAT_PCM, 24},
        {SampleEncoding::Float32, WAVE_FORMAT_IEEE_FLOAT, 32},
    };

    hr = AUDCLNT_E_UNSUPPORTED_FORMAT;
    for (const Candidate& candidate : candidates) {
        WAVEFORMATEX format{};
        format.wFormatTag = candidate.tag;
        format.nChannels = mix->nChannels;
        format.nSamplesPerSec = mix->nSamplesPerSec;
        format.wBitsPerSample = static_cast<WORD>(candidate.bits);
        format.nBlockAlign =
            static_cast<WORD>(mix->nChannels * candidate.bits / 8);
        format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
        format.cbSize = 0;

        const HRESULT attempt = ActivateExclusiveClientWithFormat(
            device, format, preferMinimumPeriod, outClient);
        if (SUCCEEDED(attempt)) {
            chosen.format = format;
            chosen.info.sampleRate = static_cast<int>(format.nSamplesPerSec);
            chosen.info.channels = static_cast<int>(format.nChannels);
            chosen.info.encoding = candidate.encoding;
            chosen.info.bitsPerSample = candidate.bits;
            chosen.valid = true;
            ::CoTaskMemFree(mix);
            return S_OK;
        }
        hr = attempt;
    }

    ::CoTaskMemFree(mix);
    return hr;
}

bool QueryEndpointFormat(IMMDeviceEnumerator* enumerator, const std::wstring& deviceId,
                         const wchar_t* kind, bool exclusive,
                         bool preferMinimumPeriod, AudioFormat& format,
                         std::wstring& friendlyName, std::wstring& error)
{
    friendlyName.clear();

    ComPtr<IMMDevice> device;
    HRESULT hr = enumerator->GetDevice(deviceId.c_str(), &device);
    if (FAILED(hr) || device == nullptr) {
        error = std::wstring(kind) + L"设备不存在或已断开 (" +
                text::DescribeHResult(hr) + L")";
        return false;
    }

    ComPtr<IPropertyStore> properties;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)) && properties != nullptr) {
        friendlyName = ReadStringProperty(properties.Get(), PKEY_Device_FriendlyName);
    }

    if (exclusive) {
        ExclusiveFormatChoice choice;
        ComPtr<IAudioClient> probeStream;
        const HRESULT exclusiveHr = TryOpenExclusiveStream(
            device.Get(), preferMinimumPeriod, probeStream, choice);
        if (FAILED(exclusiveHr) || probeStream == nullptr) {
            error = (friendlyName.empty() ? deviceId : friendlyName) +
                    L": 独占模式不可用 (" +
                    text::DescribeHResult(exclusiveHr) + L")";
            return false;
        }
        format = choice.info;
        return true;
    }

    ComPtr<IAudioClient> client;
    hr = device->Activate(IID_IAudioClient, CLSCTX_ALL, nullptr,
                          reinterpret_cast<void**>(client.ReleaseAndGetAddressOf()));
    if (FAILED(hr) || client == nullptr) {
        error = std::wstring(kind) + L"设备激活音频客户端失败 (" +
                text::DescribeHResult(hr) + L")";
        return false;
    }

    WAVEFORMATEX* mixFormat = nullptr;
    hr = client->GetMixFormat(&mixFormat);
    if (FAILED(hr) || mixFormat == nullptr) {
        error = std::wstring(kind) + L"设备读取混音格式失败 (" +
                text::DescribeHResult(hr) + L")";
        return false;
    }

    std::wstring parseError;
    const bool ok = TryAudioFormatFromWaveFormat(mixFormat, format, &parseError);
    ::CoTaskMemFree(mixFormat);

    if (!ok) {
        error = (friendlyName.empty() ? deviceId : friendlyName) + L": " + parseError;
        return false;
    }
    return true;
}

} // namespace

struct AudioEngine::Impl {
    EngineConfig config_;
    bool captureExclusive_ = false;
    bool renderExclusive_ = false;
    AudioFormat captureFormat_{};
    AudioFormat renderFormat_{};
    std::wstring inputName_;
    std::wstring outputName_;

    FloatRingBuffer ring_;
    FormatConverter converter_;
    DriftController driftController_;
    std::vector<float> convertScratch_;      // converted frames at render rate
    std::vector<uint8_t> silentCaptureBuffer_;
    std::vector<float> renderScratch_;       // frames popped from the ring
    size_t renderScratchFrames_ = 0;
    size_t prefillFrames_ = 0;
    int ringChannels_ = 0;
    size_t captureFrameBytes_ = 0;

    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> prefilled_{false};
    std::atomic<bool> renderOpened_{false};
    std::atomic<bool> running_{false};
    std::atomic<long> fatalHr_{S_OK};
    std::atomic<float> targetVolume_{0.8f};
    std::atomic<float> peak_{0.0f};
    std::atomic<uint64_t> capturedFrames_{0};
    std::atomic<uint64_t> renderedFrames_{0};
    std::atomic<uint64_t> droppedFrames_{0};
    std::atomic<uint64_t> underrunFrames_{0};
    std::atomic<uint64_t> trimmedFrames_{0};
    std::atomic<uint64_t> capturePackets_{0};
    std::atomic<uint32_t> maxCapturePacketFrames_{0};
    std::atomic<uint64_t> captureFirstPosition_{0};
    std::atomic<uint64_t> captureLastPosition_{0};
    std::atomic<uint64_t> captureFirstQpc_{0};
    std::atomic<uint64_t> captureLastQpc_{0};
    std::atomic<bool> captureHasFirst_{false};
    std::atomic<uint64_t> renderPumpCalls_{0};
    std::atomic<uint32_t> renderLastPadding_{0};
    std::atomic<uint32_t> renderMaxAvailable_{0};
    std::atomic<size_t> minRingFrames_{0};
    std::atomic<size_t> maxRingFrames_{0};
    std::atomic<float> driftCorrectionPpm_{0.0f};

    // Capture-thread-owned stream state.
    ComPtr<IMMDevice> captureDevice_;
    ComPtr<IAudioClient> captureClient_;
    ComPtr<IAudioClient3> captureClient3_;
    ComPtr<IAudioCaptureClient> captureReader_;
    SharedStreamInfo captureStreamInfo_;
    float currentGain_ = 0.8f;

    // Render-thread-owned stream state.
    ComPtr<IMMDevice> renderDevice_;
    ComPtr<IAudioClient> renderClient_;
    ComPtr<IAudioClient3> renderClient3_;
    ComPtr<IAudioRenderClient> renderWriter_;
    SharedStreamInfo renderStreamInfo_;

    HANDLE captureEvent_ = nullptr;
    HANDLE renderEvent_ = nullptr;

    std::thread captureThread_;
    std::thread renderThread_;
    std::promise<std::wstring> captureReady_;
    std::promise<std::wstring> renderReady_;

    bool Start(const EngineConfig& config, std::wstring& error);
    void Stop();
    bool PrepareFormats(std::wstring& error);
    bool OpenCaptureStream(std::wstring& error);
    bool OpenRenderStream(std::wstring& error);
    void CaptureMain();
    void RenderMain();
    void PumpCapture();
    void AdaptClockDrift();
    void TrimRingToTarget();
    void PumpRender();
    void StopCaptureStream();
    void StopRenderStream();
    void AbortThreads();
    void CloseEvents();
    EngineStats Stats() const;
};

// Nested-class names are not injected into the enclosing namespace, so alias
// the private nested type to keep out-of-line definitions readable.
using Impl = AudioEngine::Impl;

// ---------------------------------------------------------------------------
// Lifetime
// ---------------------------------------------------------------------------

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {}

AudioEngine::~AudioEngine()
{
    impl_->Stop();
}

bool AudioEngine::Start(const EngineConfig& config, std::wstring& error)
{
    return impl_->Start(config, error);
}

void AudioEngine::Stop()
{
    impl_->Stop();
}

bool AudioEngine::IsRunning() const noexcept
{
    return impl_->running_.load(std::memory_order_relaxed) &&
           !impl_->stopRequested_.load(std::memory_order_relaxed);
}

void AudioEngine::SetVolume(float volume) noexcept
{
    if (!(volume >= 0.0f)) { // also catches NaN
        volume = 0.0f;
    }
    if (volume > 1.0f) {
        volume = 1.0f;
    }
    impl_->targetVolume_.store(volume, std::memory_order_relaxed);
}

EngineStats AudioEngine::GetStats() const
{
    return impl_->Stats();
}

EngineStats Impl::Stats() const
{
    EngineStats stats;
    stats.capturedFrames = capturedFrames_.load(std::memory_order_relaxed);
    stats.renderedFrames = renderedFrames_.load(std::memory_order_relaxed);
    stats.droppedFrames = droppedFrames_.load(std::memory_order_relaxed);
    stats.underrunFrames = underrunFrames_.load(std::memory_order_relaxed);
    stats.trimmedFrames = trimmedFrames_.load(std::memory_order_relaxed);
    stats.capturePackets = capturePackets_.load(std::memory_order_relaxed);
    stats.maxCapturePacketFrames =
        static_cast<int>(maxCapturePacketFrames_.load(std::memory_order_relaxed));
    stats.captureFirstPosition =
        captureFirstPosition_.load(std::memory_order_relaxed);
    stats.captureLastPosition =
        captureLastPosition_.load(std::memory_order_relaxed);
    stats.captureFirstQpc = captureFirstQpc_.load(std::memory_order_relaxed);
    stats.captureLastQpc = captureLastQpc_.load(std::memory_order_relaxed);
    stats.renderPumpCalls = renderPumpCalls_.load(std::memory_order_relaxed);
    stats.renderLastPadding =
        static_cast<int>(renderLastPadding_.load(std::memory_order_relaxed));
    stats.renderMaxAvailable =
        static_cast<int>(renderMaxAvailable_.load(std::memory_order_relaxed));
    stats.captureExclusive = captureExclusive_;
    stats.renderExclusive = renderExclusive_;
    stats.ringFrames = ring_.ReadableFrames();
    stats.ringCapacityFrames = ring_.CapacityFrames();
    const size_t minRing = minRingFrames_.load(std::memory_order_relaxed);
    stats.minRingFrames = minRing == std::numeric_limits<size_t>::max() ? 0 : minRing;
    stats.maxRingFrames = maxRingFrames_.load(std::memory_order_relaxed);
    stats.driftCorrectionPpm = driftCorrectionPpm_.load(std::memory_order_relaxed);
    stats.peakLevel = peak_.load(std::memory_order_relaxed);
    stats.captureSampleRate = captureFormat_.sampleRate;
    stats.captureChannels = captureFormat_.channels;
    stats.renderSampleRate = renderFormat_.sampleRate;
    stats.renderChannels = renderFormat_.channels;
    stats.inputDeviceName = inputName_;
    stats.outputDeviceName = outputName_;
    stats.inputFormat = DescribeAudioFormat(captureFormat_);
    stats.outputFormat = DescribeAudioFormat(renderFormat_);
    stats.fatalHResult = fatalHr_.load(std::memory_order_relaxed);
    stats.captureUsingAudioClient3 = captureStreamInfo_.usedAudioClient3;
    stats.renderUsingAudioClient3 = renderStreamInfo_.usedAudioClient3;
    stats.capturePeriodFrames = static_cast<int>(captureStreamInfo_.periodFrames);
    stats.renderPeriodFrames = static_cast<int>(renderStreamInfo_.periodFrames);
    stats.captureBufferFrames = static_cast<int>(captureStreamInfo_.bufferFrames);
    stats.renderBufferFrames = static_cast<int>(renderStreamInfo_.bufferFrames);
    return stats;
}

bool Impl::Start(const EngineConfig& config, std::wstring& error)
{
    if (captureThread_.joinable() || renderThread_.joinable()) {
        error = L"音频引擎已在运行";
        return false;
    }
    if (config.inputDeviceId.empty() || config.outputDeviceId.empty()) {
        error = L"未指定输入或输出设备";
        return false;
    }

    config_ = config;
    float volume = config_.volume;
    if (!(volume >= 0.0f)) {
        volume = 0.0f;
    }
    if (volume > 1.0f) {
        volume = 1.0f;
    }
    config_.volume = volume;
    captureExclusive_ = config_.exclusiveCapture;
    renderExclusive_ = config_.exclusiveRender;

    stopRequested_.store(false);
    prefilled_.store(false);
    renderOpened_.store(false);
    running_.store(false);
    fatalHr_.store(S_OK);
    peak_.store(0.0f);
    capturedFrames_.store(0);
    renderedFrames_.store(0);
    droppedFrames_.store(0);
    underrunFrames_.store(0);
    trimmedFrames_.store(0);
    capturePackets_.store(0);
    maxCapturePacketFrames_.store(0);
    captureFirstPosition_.store(0);
    captureLastPosition_.store(0);
    captureFirstQpc_.store(0);
    captureLastQpc_.store(0);
    captureHasFirst_.store(false);
    renderPumpCalls_.store(0);
    renderLastPadding_.store(0);
    renderMaxAvailable_.store(0);
    targetVolume_.store(volume, std::memory_order_relaxed);
    currentGain_ = volume;

    if (!PrepareFormats(error)) {
        return false;
    }

    captureEvent_ = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    renderEvent_ = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (captureEvent_ == nullptr || renderEvent_ == nullptr) {
        error = L"创建音频事件对象失败";
        CloseEvents();
        return false;
    }

    captureReady_ = std::promise<std::wstring>();
    renderReady_ = std::promise<std::wstring>();
    auto captureFuture = captureReady_.get_future();
    auto renderFuture = renderReady_.get_future();

    try {
        captureThread_ = std::thread(&Impl::CaptureMain, this);
        renderThread_ = std::thread(&Impl::RenderMain, this);
    } catch (...) {
        error = L"创建音频线程失败";
        AbortThreads();
        return false;
    }

    const auto timeout = std::chrono::seconds(10);
    const bool captureDone =
        captureFuture.wait_for(timeout) == std::future_status::ready;
    const bool renderDone =
        renderFuture.wait_for(timeout) == std::future_status::ready;

    if (!captureDone || !renderDone) {
        error = L"音频流初始化超时";
        AbortThreads();
        return false;
    }

    const std::wstring captureError = captureFuture.get();
    const std::wstring renderError = renderFuture.get();
    if (!captureError.empty() || !renderError.empty()) {
        error = !captureError.empty() ? L"输入: " + captureError
                                      : L"输出: " + renderError;
        AbortThreads();
        return false;
    }

    running_.store(true);
    return true;
}

void Impl::Stop()
{
    stopRequested_.store(true);
    if (captureEvent_ != nullptr) {
        ::SetEvent(captureEvent_);
    }
    if (renderEvent_ != nullptr) {
        ::SetEvent(renderEvent_);
    }
    if (captureThread_.joinable()) {
        captureThread_.join();
    }
    if (renderThread_.joinable()) {
        renderThread_.join();
    }
    CloseEvents();
    running_.store(false);
}

void Impl::AbortThreads()
{
    stopRequested_.store(true);
    if (captureEvent_ != nullptr) {
        ::SetEvent(captureEvent_);
    }
    if (renderEvent_ != nullptr) {
        ::SetEvent(renderEvent_);
    }
    if (captureThread_.joinable()) {
        captureThread_.join();
    }
    if (renderThread_.joinable()) {
        renderThread_.join();
    }
    CloseEvents();
    running_.store(false);
}

void Impl::CloseEvents()
{
    if (captureEvent_ != nullptr) {
        ::CloseHandle(captureEvent_);
        captureEvent_ = nullptr;
    }
    if (renderEvent_ != nullptr) {
        ::CloseHandle(renderEvent_);
        renderEvent_ = nullptr;
    }
}

// ---------------------------------------------------------------------------
// Setup (control thread)
// ---------------------------------------------------------------------------

bool Impl::PrepareFormats(std::wstring& error)
{
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = ::CoCreateInstance(
        CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, IID_IMMDeviceEnumerator,
        reinterpret_cast<void**>(enumerator.ReleaseAndGetAddressOf()));
    if (FAILED(hr) || enumerator == nullptr) {
        error = L"创建设备枚举器失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    if (!QueryEndpointFormat(enumerator.Get(), config_.inputDeviceId, L"输入",
                             captureExclusive_, /*preferMinimumPeriod=*/false,
                             captureFormat_, inputName_, error)) {
        return false;
    }
    if (!QueryEndpointFormat(enumerator.Get(), config_.outputDeviceId, L"输出",
                             renderExclusive_, /*preferMinimumPeriod=*/true,
                             renderFormat_, outputName_, error)) {
        return false;
    }

    if (captureFormat_.channels > FormatConverter::kMaxChannels) {
        error = L"输入设备声道数超出上限 (8ch)";
        return false;
    }
    if (renderFormat_.channels > FormatConverter::kMaxChannels) {
        error = L"输出设备声道数超出上限 (8ch)";
        return false;
    }

    ringChannels_ = renderFormat_.channels;
    const size_t capacityFrames =
        NextPowerOfTwo(static_cast<size_t>(renderFormat_.sampleRate) / 2); // ~0.5 s
    if (!ring_.Init(capacityFrames, static_cast<size_t>(ringChannels_))) {
        error = L"分配环形缓冲区失败";
        return false;
    }
    if (!converter_.Init(captureFormat_, renderFormat_.sampleRate, ringChannels_)) {
        error = L"不支持的输入音频格式: " + DescribeAudioFormat(captureFormat_);
        return false;
    }

    int prefillMs = config_.prefillMs;
    if (prefillMs < 10) {
        prefillMs = 10;
    }
    prefillFrames_ = static_cast<size_t>(renderFormat_.sampleRate) *
                     static_cast<size_t>(prefillMs) / 1000;
    if (prefillFrames_ > capacityFrames / 2) {
        prefillFrames_ = capacityFrames / 2;
    }

    driftController_.Init(prefillFrames_);
    driftCorrectionPpm_.store(0.0f, std::memory_order_relaxed);
    minRingFrames_.store(std::numeric_limits<size_t>::max(),
                         std::memory_order_relaxed);
    maxRingFrames_.store(0, std::memory_order_relaxed);

    convertScratch_.assign(
        static_cast<size_t>(renderFormat_.sampleRate) *
            static_cast<size_t>(ringChannels_),
        0.0f);

    captureFrameBytes_ = static_cast<size_t>(captureFormat_.channels) *
                         BytesPerSample(captureFormat_.encoding);
    silentCaptureBuffer_.assign(
        static_cast<size_t>(captureFormat_.sampleRate) * captureFrameBytes_, 0);

    renderScratchFrames_ = static_cast<size_t>(renderFormat_.sampleRate) / 5; // 200 ms
    if (renderScratchFrames_ < 4096) {
        renderScratchFrames_ = 4096;
    }
    renderScratch_.assign(renderScratchFrames_ * static_cast<size_t>(ringChannels_),
                          0.0f);
    return true;
}

// ---------------------------------------------------------------------------
// Capture thread
// ---------------------------------------------------------------------------

bool Impl::OpenCaptureStream(std::wstring& error)
{
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = ::CoCreateInstance(
        CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, IID_IMMDeviceEnumerator,
        reinterpret_cast<void**>(enumerator.ReleaseAndGetAddressOf()));
    if (FAILED(hr)) {
        error = L"创建设备枚举器失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    hr = enumerator->GetDevice(config_.inputDeviceId.c_str(), &captureDevice_);
    if (FAILED(hr) || captureDevice_ == nullptr) {
        error = L"打开输入设备失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    if (captureExclusive_) {
        ExclusiveFormatChoice choice;
        hr = TryOpenExclusiveStream(captureDevice_.Get(),
                                    /*preferMinimumPeriod=*/false,
                                    captureClient_, choice);
        if (FAILED(hr) || captureClient_ == nullptr) {
            error = L"初始化输入独占流失败 (" + text::DescribeHResult(hr) + L")";
            return false;
        }
        UINT32 bufferFrames = 0;
        hr = captureClient_->GetBufferSize(&bufferFrames);
        if (FAILED(hr) || bufferFrames == 0) {
            error = L"读取输入独占缓冲大小失败 (" + text::DescribeHResult(hr) + L")";
            return false;
        }
        captureStreamInfo_.usedAudioClient3 = false;
        captureStreamInfo_.periodFrames = bufferFrames; // period == buffer here
        captureStreamInfo_.bufferFrames = bufferFrames;
    } else {
        hr = E_NOINTERFACE;
        if (config_.useLowLatency) {
            hr = captureDevice_->Activate(
                IID_IAudioClient3, CLSCTX_ALL, nullptr,
                reinterpret_cast<void**>(captureClient3_.ReleaseAndGetAddressOf()));
        }
        if (SUCCEEDED(hr) && captureClient3_ != nullptr) {
            captureClient_ = captureClient3_; // IAudioClient3 derives from IAudioClient
        } else {
            captureClient3_.Reset();
            hr = captureDevice_->Activate(
                IID_IAudioClient, CLSCTX_ALL, nullptr,
                reinterpret_cast<void**>(captureClient_.ReleaseAndGetAddressOf()));
            if (FAILED(hr) || captureClient_ == nullptr) {
                error = L"激活输入音频客户端失败 (" + text::DescribeHResult(hr) + L")";
                return false;
            }
        }

        WAVEFORMATEX* mixFormat = nullptr;
        hr = captureClient_->GetMixFormat(&mixFormat);
        if (FAILED(hr) || mixFormat == nullptr) {
            error = L"读取输入混音格式失败 (" + text::DescribeHResult(hr) + L")";
            return false;
        }

        hr = InitializeSharedStream(captureClient3_.Get(), captureClient_.Get(),
                                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                    config_.captureBufferMs, config_.preferredPeriodMs,
                                    mixFormat, captureStreamInfo_);
        ::CoTaskMemFree(mixFormat);
        if (FAILED(hr) || captureStreamInfo_.bufferFrames == 0) {
            error = L"初始化输入流失败 (" + text::DescribeHResult(hr) + L")";
            return false;
        }
    }

    hr = captureClient_->SetEventHandle(captureEvent_);
    if (FAILED(hr)) {
        error = L"输入流绑定事件失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    hr = captureClient_->GetService(
        IID_IAudioCaptureClient,
        reinterpret_cast<void**>(captureReader_.ReleaseAndGetAddressOf()));
    if (FAILED(hr) || captureReader_ == nullptr) {
        error = L"获取输入缓冲区接口失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    if (captureExclusive_ && renderExclusive_) {
        // Exclusive full-duplex: some drivers reject the second endpoint while
        // the first is already running. Open both streams, then start capture;
        // the render thread starts later once prefill is reached.
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!renderOpened_.load(std::memory_order_acquire) &&
               !stopRequested_.load(std::memory_order_relaxed) &&
               std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    hr = captureClient_->Start();
    if (FAILED(hr)) {
        error = L"启动输入流失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }
    return true;
}

void Impl::CaptureMain()
{
    const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MmcssRegistration mmcss;
    if (mmcss.IsActive()) {
        mmcss.SetPriority(AVRT_PRIORITY_HIGH);
    }

    std::wstring error;
    if (FAILED(comResult)) {
        error = L"音频线程 COM 初始化失败 (" +
                text::DescribeHResult(comResult) + L")";
    } else if (!OpenCaptureStream(error)) {
        // error populated by OpenCaptureStream
    }

    captureReady_.set_value(error);

    if (error.empty()) {
        while (!stopRequested_.load(std::memory_order_relaxed)) {
            const DWORD waitResult = ::WaitForSingleObject(captureEvent_, 100);
            if (stopRequested_.load(std::memory_order_relaxed)) {
                break;
            }
            if (waitResult == WAIT_OBJECT_0) {
                PumpCapture();
            }
            if (FAILED(fatalHr_.load(std::memory_order_relaxed))) {
                break;
            }
        }
    }

    StopCaptureStream();
    if (SUCCEEDED(comResult)) {
        ::CoUninitialize();
    }
}

void Impl::StopCaptureStream()
{
    if (captureClient_ != nullptr) {
        captureClient_->Stop();
    }
    captureReader_.Reset();
    captureClient_.Reset();
    captureClient3_.Reset();
    captureDevice_.Reset();
}

void Impl::PumpCapture()
{
    const int dstChannels = ringChannels_;
    const size_t maxFrames =
        convertScratch_.size() / static_cast<size_t>(dstChannels);

    UINT32 packetFrames = 0;
    HRESULT hr = captureReader_->GetNextPacketSize(&packetFrames);

    while (SUCCEEDED(hr) && packetFrames > 0) {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        UINT64 devicePosition = 0;
        UINT64 qpcPosition = 0;
        hr = captureReader_->GetBuffer(&data, &frames, &flags, &devicePosition,
                                       &qpcPosition);
        if (FAILED(hr)) {
            fatalHr_.store(hr, std::memory_order_relaxed);
            return;
        }

        if (!captureHasFirst_.load(std::memory_order_relaxed)) {
            captureFirstPosition_.store(devicePosition, std::memory_order_relaxed);
            captureFirstQpc_.store(qpcPosition, std::memory_order_relaxed);
            captureHasFirst_.store(true, std::memory_order_release);
        }
        captureLastPosition_.store(devicePosition + frames,
                                   std::memory_order_relaxed);
        captureLastQpc_.store(qpcPosition, std::memory_order_relaxed);

        capturePackets_.fetch_add(1, std::memory_order_relaxed);
        uint32_t previousMax =
            maxCapturePacketFrames_.load(std::memory_order_relaxed);
        while (frames > previousMax &&
               !maxCapturePacketFrames_.compare_exchange_weak(
                   previousMax, frames, std::memory_order_relaxed)) {
        }

        size_t converted = 0;
        const bool silent =
            data == nullptr || (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
        if (silent) {
            const size_t bytes = static_cast<size_t>(frames) * captureFrameBytes_;
            if (bytes <= silentCaptureBuffer_.size()) {
                converted = converter_.Convert(silentCaptureBuffer_.data(), frames,
                                               convertScratch_.data(), maxFrames);
            } else {
                converted = std::min<size_t>(frames, maxFrames);
                std::fill_n(convertScratch_.data(),
                            converted * static_cast<size_t>(dstChannels), 0.0f);
            }
        } else {
            converted = converter_.Convert(data, frames, convertScratch_.data(),
                                           maxFrames);
        }

        const size_t sampleCount = converted * static_cast<size_t>(dstChannels);
        const float* samples = convertScratch_.data();

        // Input level is measured before the monitoring volume is applied.
        float blockPeak = 0.0f;
        for (size_t i = 0; i < sampleCount; ++i) {
            const float magnitude = std::fabs(samples[i]);
            if (magnitude > blockPeak) {
                blockPeak = magnitude;
            }
        }
        const float decayed = peak_.load(std::memory_order_relaxed) * 0.85f;
        peak_.store(blockPeak > decayed ? blockPeak : decayed,
                    std::memory_order_relaxed);

        // Ramp the gain across the block so volume changes do not click.
        const float target = targetVolume_.load(std::memory_order_relaxed);
        const float start = currentGain_;
        if (sampleCount > 0) {
            const float step = (target - start) / static_cast<float>(sampleCount);
            float gain = start;
            for (size_t i = 0; i < sampleCount; ++i) {
                gain += step;
                convertScratch_[i] *= gain;
            }
        }
        currentGain_ = target;

        const size_t pushed = ring_.Push(convertScratch_.data(), converted);
        droppedFrames_.fetch_add(converted - pushed, std::memory_order_relaxed);
        capturedFrames_.fetch_add(converted, std::memory_order_relaxed);

        hr = captureReader_->ReleaseBuffer(frames);
        if (FAILED(hr)) {
            fatalHr_.store(hr, std::memory_order_relaxed);
            return;
        }
        hr = captureReader_->GetNextPacketSize(&packetFrames);
    }

    if (FAILED(hr)) {
        fatalHr_.store(hr, std::memory_order_relaxed);
        return;
    }

    if (!prefilled_.load(std::memory_order_relaxed) &&
        ring_.ReadableFrames() >= prefillFrames_) {
        prefilled_.store(true, std::memory_order_release);
    }

    if (prefilled_.load(std::memory_order_relaxed)) {
        AdaptClockDrift();
    }
}

void Impl::AdaptClockDrift()
{
    const size_t level = ring_.ReadableFrames();

    size_t minLevel = minRingFrames_.load(std::memory_order_relaxed);
    while (level < minLevel &&
           !minRingFrames_.compare_exchange_weak(minLevel, level,
                                                 std::memory_order_relaxed)) {
    }
    size_t maxLevel = maxRingFrames_.load(std::memory_order_relaxed);
    while (level > maxLevel &&
           !maxRingFrames_.compare_exchange_weak(maxLevel, level,
                                                 std::memory_order_relaxed)) {
    }

    const double factor = driftController_.Update(level);
    converter_.SetRatioFactor(factor);
    driftCorrectionPpm_.store(static_cast<float>((factor - 1.0) * 1.0e6),
                              std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// Render thread
// ---------------------------------------------------------------------------

bool Impl::OpenRenderStream(std::wstring& error)
{
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = ::CoCreateInstance(
        CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, IID_IMMDeviceEnumerator,
        reinterpret_cast<void**>(enumerator.ReleaseAndGetAddressOf()));
    if (FAILED(hr)) {
        error = L"创建设备枚举器失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    hr = enumerator->GetDevice(config_.outputDeviceId.c_str(), &renderDevice_);
    if (FAILED(hr) || renderDevice_ == nullptr) {
        error = L"打开输出设备失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    if (renderExclusive_) {
        ExclusiveFormatChoice choice;
        hr = TryOpenExclusiveStream(renderDevice_.Get(),
                                    /*preferMinimumPeriod=*/true, renderClient_,
                                    choice);
        if (FAILED(hr) || renderClient_ == nullptr) {
            error = L"初始化输出独占流失败 (" + text::DescribeHResult(hr) + L")";
            return false;
        }
        UINT32 bufferFrames = 0;
        hr = renderClient_->GetBufferSize(&bufferFrames);
        if (FAILED(hr) || bufferFrames == 0) {
            error = L"读取输出独占缓冲大小失败 (" + text::DescribeHResult(hr) + L")";
            return false;
        }
        renderStreamInfo_.usedAudioClient3 = false;
        renderStreamInfo_.periodFrames = bufferFrames;
        renderStreamInfo_.bufferFrames = bufferFrames;
    } else {
        hr = E_NOINTERFACE;
        if (config_.useLowLatency) {
            hr = renderDevice_->Activate(
                IID_IAudioClient3, CLSCTX_ALL, nullptr,
                reinterpret_cast<void**>(renderClient3_.ReleaseAndGetAddressOf()));
        }
        if (SUCCEEDED(hr) && renderClient3_ != nullptr) {
            renderClient_ = renderClient3_; // IAudioClient3 derives from IAudioClient
        } else {
            renderClient3_.Reset();
            hr = renderDevice_->Activate(
                IID_IAudioClient, CLSCTX_ALL, nullptr,
                reinterpret_cast<void**>(renderClient_.ReleaseAndGetAddressOf()));
            if (FAILED(hr) || renderClient_ == nullptr) {
                error = L"激活输出音频客户端失败 (" + text::DescribeHResult(hr) + L")";
                return false;
            }
        }

        WAVEFORMATEX* mixFormat = nullptr;
        hr = renderClient_->GetMixFormat(&mixFormat);
        if (FAILED(hr) || mixFormat == nullptr) {
            error = L"读取输出混音格式失败 (" + text::DescribeHResult(hr) + L")";
            return false;
        }

        hr = InitializeSharedStream(renderClient3_.Get(), renderClient_.Get(),
                                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                    config_.renderBufferMs,
                                    config_.preferredPeriodMs, mixFormat,
                                    renderStreamInfo_);
        ::CoTaskMemFree(mixFormat);
        if (FAILED(hr) || renderStreamInfo_.bufferFrames == 0) {
            error = L"初始化输出流失败 (" + text::DescribeHResult(hr) + L")";
            return false;
        }
    }

    hr = renderClient_->SetEventHandle(renderEvent_);
    if (FAILED(hr)) {
        error = L"输出流绑定事件失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    hr = renderClient_->GetService(
        IID_IAudioRenderClient,
        reinterpret_cast<void**>(renderWriter_.ReleaseAndGetAddressOf()));
    if (FAILED(hr) || renderWriter_ == nullptr) {
        error = L"获取输出缓冲区接口失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    return true;
}

void Impl::RenderMain()
{
    const HRESULT comResult = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MmcssRegistration mmcss;
    if (mmcss.IsActive()) {
        mmcss.SetPriority(AVRT_PRIORITY_HIGH);
    }

    std::wstring error;
    if (FAILED(comResult)) {
        error = L"音频线程 COM 初始化失败 (" +
                text::DescribeHResult(comResult) + L")";
    } else if (!OpenRenderStream(error)) {
        // error populated by OpenRenderStream
    }

    // Unblock the capture thread even when opening failed; the control thread
    // will surface the error and abort.
    renderOpened_.store(true, std::memory_order_release);
    renderReady_.set_value(error);
    if (error.empty()) {
        // Wait until the capture path has banked enough audio, otherwise the
        // render stream would start immediately with an underrun.
        while (!prefilled_.load(std::memory_order_acquire) &&
               !stopRequested_.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            if (FAILED(fatalHr_.load(std::memory_order_relaxed))) {
                break;
            }
        }

        if (!stopRequested_.load(std::memory_order_relaxed) &&
            SUCCEEDED(fatalHr_.load(std::memory_order_relaxed))) {
            const HRESULT startResult = renderClient_->Start();
            if (FAILED(startResult)) {
                fatalHr_.store(startResult, std::memory_order_relaxed);
            } else {
                // Cold-start latency: the capture side keeps filling while the
                // render stream spins up. Drop the excess once so the perceived
                // latency starts at the configured target instead of drifting
                // down over minutes.
                TrimRingToTarget();

                while (!stopRequested_.load(std::memory_order_relaxed) &&
                       SUCCEEDED(fatalHr_.load(std::memory_order_relaxed))) {
                    const DWORD waitResult =
                        ::WaitForSingleObject(renderEvent_, 100);
                    if (stopRequested_.load(std::memory_order_relaxed)) {
                        break;
                    }
                    if (waitResult == WAIT_OBJECT_0) {
                        PumpRender();
                    }
                }
            }
        }
    }

    StopRenderStream();
    if (SUCCEEDED(comResult)) {
        ::CoUninitialize();
    }
}

void Impl::StopRenderStream()
{
    if (renderClient_ != nullptr) {
        renderClient_->Stop();
    }
    renderWriter_.Reset();
    renderClient_.Reset();
    renderClient3_.Reset();
    renderDevice_.Reset();
}

void Impl::TrimRingToTarget()
{
    size_t level = ring_.ReadableFrames();
    if (level <= prefillFrames_) {
        return;
    }

    size_t excess = level - prefillFrames_;
    while (excess > 0) {
        const size_t chunk = std::min(excess, renderScratchFrames_);
        const size_t popped = ring_.Pop(renderScratch_.data(), chunk);
        if (popped == 0) {
            break;
        }
        excess -= popped;
        trimmedFrames_.fetch_add(popped, std::memory_order_relaxed);
    }
}

void Impl::PumpRender()
{
    renderPumpCalls_.fetch_add(1, std::memory_order_relaxed);

    UINT32 padding = 0;
    HRESULT hr = renderClient_->GetCurrentPadding(&padding);
    if (FAILED(hr)) {
        fatalHr_.store(hr, std::memory_order_relaxed);
        return;
    }
    renderLastPadding_.store(padding, std::memory_order_relaxed);
    const UINT32 bufferFrames = renderStreamInfo_.bufferFrames;
    if (padding > bufferFrames) {
        padding = bufferFrames;
    }
    UINT32 available = bufferFrames - padding;
    if (renderExclusive_ && available == 0) {
        // Exclusive-mode drivers commonly report the whole buffer as padding
        // even though it is writable once per event. Fill the full buffer.
        available = bufferFrames;
    }
    if (available == 0) {
        return;
    }
    uint32_t maxAvailable =
        renderMaxAvailable_.load(std::memory_order_relaxed);
    while (available > maxAvailable &&
           !renderMaxAvailable_.compare_exchange_weak(
               maxAvailable, available, std::memory_order_relaxed)) {
    }
    if (available > renderScratchFrames_) {
        available = static_cast<UINT32>(renderScratchFrames_);
    }

    BYTE* buffer = nullptr;
    hr = renderWriter_->GetBuffer(available, &buffer);
    if (FAILED(hr) || buffer == nullptr) {
        fatalHr_.store(FAILED(hr) ? hr : E_POINTER, std::memory_order_relaxed);
        return;
    }

    const size_t read = ring_.Pop(renderScratch_.data(), available);
    if (read < available) {
        std::fill_n(renderScratch_.data() + read * static_cast<size_t>(ringChannels_),
                    (available - read) * static_cast<size_t>(ringChannels_), 0.0f);
        underrunFrames_.fetch_add(available - read, std::memory_order_relaxed);
    }

    EncodeInterleaved(renderScratch_.data(), available,
                      static_cast<size_t>(ringChannels_), renderFormat_.encoding,
                      buffer);

    hr = renderWriter_->ReleaseBuffer(available, 0);
    if (FAILED(hr)) {
        fatalHr_.store(hr, std::memory_order_relaxed);
        return;
    }
    renderedFrames_.fetch_add(available, std::memory_order_relaxed);
}

} // namespace micmonitor
