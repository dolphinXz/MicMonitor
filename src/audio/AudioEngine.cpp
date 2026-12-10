// WASAPI IID/CLSID symbols are instantiated locally for MinGW compatibility.
#define INITGUID

#include "audio/AudioEngine.h"

#include "audio/AudioFormat.h"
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
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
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

bool QueryEndpointFormat(IMMDeviceEnumerator* enumerator, const std::wstring& deviceId,
                         const wchar_t* kind, AudioFormat& format,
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
    AudioFormat captureFormat_{};
    AudioFormat renderFormat_{};
    std::wstring inputName_;
    std::wstring outputName_;

    FloatRingBuffer ring_;
    FormatConverter converter_;
    std::vector<float> convertScratch_;      // converted frames at render rate
    std::vector<uint8_t> silentCaptureBuffer_;
    std::vector<float> renderScratch_;       // frames popped from the ring
    size_t renderScratchFrames_ = 0;
    size_t prefillFrames_ = 0;
    int ringChannels_ = 0;
    size_t captureFrameBytes_ = 0;

    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> prefilled_{false};
    std::atomic<bool> running_{false};
    std::atomic<long> fatalHr_{S_OK};
    std::atomic<float> targetVolume_{0.8f};
    std::atomic<float> peak_{0.0f};
    std::atomic<uint64_t> capturedFrames_{0};
    std::atomic<uint64_t> renderedFrames_{0};
    std::atomic<uint64_t> droppedFrames_{0};
    std::atomic<uint64_t> underrunFrames_{0};

    // Capture-thread-owned stream state.
    ComPtr<IMMDevice> captureDevice_;
    ComPtr<IAudioClient> captureClient_;
    ComPtr<IAudioCaptureClient> captureReader_;
    UINT32 captureBufferFrames_ = 0;
    float currentGain_ = 0.8f;

    // Render-thread-owned stream state.
    ComPtr<IMMDevice> renderDevice_;
    ComPtr<IAudioClient> renderClient_;
    ComPtr<IAudioRenderClient> renderWriter_;
    UINT32 renderBufferFrames_ = 0;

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
    stats.ringFrames = ring_.ReadableFrames();
    stats.ringCapacityFrames = ring_.CapacityFrames();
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

    stopRequested_.store(false);
    prefilled_.store(false);
    running_.store(false);
    fatalHr_.store(S_OK);
    peak_.store(0.0f);
    capturedFrames_.store(0);
    renderedFrames_.store(0);
    droppedFrames_.store(0);
    underrunFrames_.store(0);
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
                             captureFormat_, inputName_, error)) {
        return false;
    }
    if (!QueryEndpointFormat(enumerator.Get(), config_.outputDeviceId, L"输出",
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

    hr = captureDevice_->Activate(
        IID_IAudioClient, CLSCTX_ALL, nullptr,
        reinterpret_cast<void**>(captureClient_.ReleaseAndGetAddressOf()));
    if (FAILED(hr) || captureClient_ == nullptr) {
        error = L"激活输入音频客户端失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    WAVEFORMATEX* mixFormat = nullptr;
    hr = captureClient_->GetMixFormat(&mixFormat);
    if (FAILED(hr) || mixFormat == nullptr) {
        error = L"读取输入混音格式失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    hr = captureClient_->Initialize(
        AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
        MillisecondsToRefTime(config_.captureBufferMs), 0, mixFormat, nullptr);
    ::CoTaskMemFree(mixFormat);
    if (FAILED(hr)) {
        error = L"初始化输入流失败 (" + text::DescribeHResult(hr) + L")";
        return false;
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

    hr = captureClient_->GetBufferSize(&captureBufferFrames_);
    if (FAILED(hr)) {
        error = L"读取输入缓冲区大小失败 (" + text::DescribeHResult(hr) + L")";
        return false;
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
        hr = captureReader_->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if (FAILED(hr)) {
            fatalHr_.store(hr, std::memory_order_relaxed);
            return;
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

    hr = renderDevice_->Activate(
        IID_IAudioClient, CLSCTX_ALL, nullptr,
        reinterpret_cast<void**>(renderClient_.ReleaseAndGetAddressOf()));
    if (FAILED(hr) || renderClient_ == nullptr) {
        error = L"激活输出音频客户端失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    WAVEFORMATEX* mixFormat = nullptr;
    hr = renderClient_->GetMixFormat(&mixFormat);
    if (FAILED(hr) || mixFormat == nullptr) {
        error = L"读取输出混音格式失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    hr = renderClient_->Initialize(
        AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
        MillisecondsToRefTime(config_.renderBufferMs), 0, mixFormat, nullptr);
    ::CoTaskMemFree(mixFormat);
    if (FAILED(hr)) {
        error = L"初始化输出流失败 (" + text::DescribeHResult(hr) + L")";
        return false;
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

    hr = renderClient_->GetBufferSize(&renderBufferFrames_);
    if (FAILED(hr)) {
        error = L"读取输出缓冲区大小失败 (" + text::DescribeHResult(hr) + L")";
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
    renderDevice_.Reset();
}

void Impl::PumpRender()
{
    UINT32 padding = 0;
    HRESULT hr = renderClient_->GetCurrentPadding(&padding);
    if (FAILED(hr)) {
        fatalHr_.store(hr, std::memory_order_relaxed);
        return;
    }
    if (padding > renderBufferFrames_) {
        padding = renderBufferFrames_;
    }
    UINT32 available = renderBufferFrames_ - padding;
    if (available == 0) {
        return;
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
