#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace micmonitor {

// Lock-free single-producer / single-consumer ring buffer of interleaved float
// frames. Exactly one thread may call Push and one (different) thread may call
// Pop; any thread may query the level. All storage is allocated in Init() on
// the control thread so the audio path never allocates.
class FloatRingBuffer {
public:
    FloatRingBuffer() = default;
    FloatRingBuffer(const FloatRingBuffer&) = delete;
    FloatRingBuffer& operator=(const FloatRingBuffer&) = delete;

    // Rounds capacity up to a power of two. Control thread only.
    bool Init(size_t capacityFrames, size_t channels);
    // Only valid while no producer/consumer is active.
    void Reset() noexcept;

    size_t CapacityFrames() const noexcept { return capacityFrames_; }
    size_t Channels() const noexcept { return channels_; }

    // Frames available to read (approximate when called from the producer side,
    // which is fine for level monitoring).
    size_t ReadableFrames() const noexcept;
    size_t WritableFrames() const noexcept;

    // Producer: returns the number of frames actually written (<= frameCount).
    size_t Push(const float* interleavedFrames, size_t frameCount) noexcept;
    // Consumer: returns the number of frames actually read (<= frameCount).
    size_t Pop(float* interleavedDestination, size_t frameCount) noexcept;

private:
    static size_t RoundUpPowerOfTwo(size_t value) noexcept;

    std::vector<float> storage_;
    size_t capacityFrames_ = 0;
    size_t channels_ = 0;

    // Monotonic frame counters; never wrap in practice (2^64 frames).
    alignas(64) std::atomic<uint64_t> writeFrames_{0};
    alignas(64) std::atomic<uint64_t> readFrames_{0};
};

} // namespace micmonitor
