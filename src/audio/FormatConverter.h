#pragma once

#include "audio/AudioFormat.h"

#include <cstddef>
#include <cstdint>

namespace micmonitor {

// Converts interleaved capture-device frames into interleaved float32 frames at
// the render device's sample rate and channel count.
//
// - Decodes float32 / pcm16 / pcm24 / pcm32
// - Channel mapping: equal counts pass through, mono is replicated, stereo<-multi
//   takes the first two channels, multi<-stereo fills the rest with silence,
//   mono output averages all input channels
// - Sample rate change uses linear interpolation with state across blocks
//
// All buffers are preallocated by Init() on the control thread; Convert() is
// allocation-free and real-time safe.
class FormatConverter {
public:
    static constexpr int kMaxChannels = 8;

    FormatConverter() = default;
    FormatConverter(const FormatConverter&) = delete;
    FormatConverter& operator=(const FormatConverter&) = delete;

    // Returns false for unsupported/over-limit formats.
    bool Init(const AudioFormat& source, int destinationSampleRate, int destinationChannels);
    void Reset() noexcept;

    bool IsInitialized() const noexcept { return initialized_; }
    const AudioFormat& SourceFormat() const noexcept { return source_; }
    int DestinationChannels() const noexcept { return destinationChannels_; }

    // Clock-drift compensation hook: multiplies the base source-frames-per-
    // output-frame ratio. Values outside [0.25, 4.0] are ignored. Call from the
    // capture thread only.
    void SetRatioFactor(double factor) noexcept;
    double RatioFactor() const noexcept { return ratioFactor_; }

    // Converts up to dstCapacityFrames destination frames. Returns the number of
    // frames written. Source frames not consumed this pass (only possible when
    // the destination capacity is exhausted) are dropped.
    size_t Convert(const uint8_t* sourceData, size_t sourceFrames,
                   float* destinationInterleaved, size_t dstCapacityFrames) noexcept;

    // Upper bound of destination frames produced for a source block.
    size_t MaxOutputFrames(size_t sourceFrames) const noexcept;

private:
    void DecodeFrame(const uint8_t* frame, float* destinationFrame) const noexcept;

    AudioFormat source_{};
    int destinationChannels_ = 0;
    size_t sourceBytesPerSample_ = 0;
    size_t sourceFrameBytes_ = 0;
    double baseFramesPerOutputFrame_ = 1.0; // nominal source frames per output frame
    double framesPerOutputFrame_ = 1.0;     // nominal ratio * ratioFactor_
    double ratioFactor_ = 1.0;
    double position_ = 0.0;
    float previousFrame_[kMaxChannels]{};
    bool initialized_ = false;
};

} // namespace micmonitor
