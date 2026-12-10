#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace micmonitor {

struct EngineConfig {
    std::wstring inputDeviceId;   // capture endpoint (required)
    std::wstring outputDeviceId;  // render endpoint (required)

    float volume = 0.8f;          // 0..1, clamped

    // Shared-mode stream buffer durations requested from WASAPI when
    // IAudioClient3 is unavailable (fallback path).
    int captureBufferMs = 20;
    int renderBufferMs = 20;

    // Requested shared-mode engine period in milliseconds for IAudioClient3.
    // 0 requests the engine default period; values are clamped to the range
    // reported by GetSharedModeEnginePeriod.
    int preferredPeriodMs = 0;

    // When false, skips IAudioClient3 and always uses the classic
    // IAudioClient shared-mode path (escape hatch for driver problems).
    bool useLowLatency = true;

    // Opt-in WASAPI exclusive mode: lowest possible device buffering, but
    // while active other applications cannot play to / record from the chosen
    // endpoints. Off by default; the shared-mode guarantee is the norm.
    // Capture and render can be enabled separately: some codecs refuse one
    // exclusive endpoint while the other one is in use.
    bool exclusiveCapture = false;
    bool exclusiveRender = false;

    // Convenience: enable exclusive mode on both endpoints.
    void SetExclusive(bool enabled) noexcept
    {
        exclusiveCapture = enabled;
        exclusiveRender = enabled;
    }

    // Render starts once this much audio sits in the ring buffer.
    int prefillMs = 40;
};

// Live telemetry. Read from the control thread only.
struct EngineStats {
    uint64_t capturedFrames = 0;   // frames produced by the capture thread
    uint64_t renderedFrames = 0;   // frames delivered to the render endpoint
    uint64_t droppedFrames = 0;    // frames lost because the ring was full
    uint64_t underrunFrames = 0;   // silence inserted because the ring ran dry
    uint64_t trimmedFrames = 0;    // excess frames discarded right after start
    uint64_t capturePackets = 0;   // number of capture packets processed
    int maxCapturePacketFrames = 0;
    // First/last capture device position and QPC (100 ns) for clock diagnosis.
    uint64_t captureFirstPosition = 0;
    uint64_t captureLastPosition = 0;
    uint64_t captureFirstQpc = 0;
    uint64_t captureLastQpc = 0;
    uint64_t renderPumpCalls = 0;
    int renderLastPadding = 0;
    int renderMaxAvailable = 0;
    size_t ringFrames = 0;         // current buffered frames
    size_t ringCapacityFrames = 0;
    size_t minRingFrames = 0;      // lowest buffered level after prefill (0 = unknown)
    size_t maxRingFrames = 0;
    float driftCorrectionPpm = 0.0f; // clock-drift correction currently applied
    float peakLevel = 0.0f;        // input peak before volume, 0..~1+
    int captureSampleRate = 0;
    int captureChannels = 0;
    int renderSampleRate = 0;
    int renderChannels = 0;
    std::wstring inputDeviceName;
    std::wstring outputDeviceName;
    std::wstring inputFormat;      // e.g. "48000 Hz / 2ch / float32"
    std::wstring outputFormat;
    long fatalHResult = 0;         // first runtime failure, S_OK if none

    // Stream mode actually negotiated with WASAPI.
    bool captureExclusive = false;
    bool renderExclusive = false;
    bool captureUsingAudioClient3 = false;
    bool renderUsingAudioClient3 = false;
    int capturePeriodFrames = 0;   // 0 when unknown (IAudioClient fallback)
    int renderPeriodFrames = 0;
    int captureBufferFrames = 0;
    int renderBufferFrames = 0;
};

// WASAPI shared-mode microphone monitoring engine.
//
// Threading model:
//   - control thread: Start/Stop/GetStats/SetVolume
//   - capture thread: IAudioCaptureClient -> decode/convert -> SPSC ring
//   - render thread: SPSC ring -> encode -> IAudioRenderClient
//
// The audio threads never allocate, lock, log, or touch the UI. Runtime errors
// surface as EngineStats::fatalHResult and stop the stream.
class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // Starts capture and render threads and waits until both streams are open.
    // COM must be initialized on the calling thread. On failure `error` holds a
    // diagnostic message and any partially created resources are released.
    bool Start(const EngineConfig& config, std::wstring& error);

    // Idempotent. Waits for both audio threads to exit.
    void Stop();

    bool IsRunning() const noexcept;

    // Thread-safe; applied with a short ramp at the next capture block.
    void SetVolume(float volume) noexcept;

    EngineStats GetStats() const;

    // Opaque implementation type, public only so out-of-line definitions in
    // AudioEngine.cpp can name it; users cannot construct or inspect it.
    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} // namespace micmonitor
