#include "audio/RingBuffer.h"

#include <algorithm>
#include <cstring>

namespace micmonitor {

size_t FloatRingBuffer::RoundUpPowerOfTwo(size_t value) noexcept
{
    if (value == 0) {
        return 0;
    }
    --value;
    value |= value >> 1;
    value |= value >> 2;
    value |= value >> 4;
    value |= value >> 8;
    value |= value >> 16;
#if SIZE_MAX > 0xFFFFFFFFu
    value |= value >> 32;
#endif
    return value + 1;
}

bool FloatRingBuffer::Init(size_t capacityFrames, size_t channels)
{
    if (channels == 0) {
        return false;
    }
    if (capacityFrames < 2) {
        capacityFrames = 2;
    }

    const size_t rounded = RoundUpPowerOfTwo(capacityFrames);
    if (rounded == 0 || rounded > (size_t{1} << 24)) {
        return false;
    }

    try {
        storage_.assign(rounded * channels, 0.0f);
    } catch (...) {
        return false;
    }

    capacityFrames_ = rounded;
    channels_ = channels;
    writeFrames_.store(0, std::memory_order_relaxed);
    readFrames_.store(0, std::memory_order_relaxed);
    return true;
}

void FloatRingBuffer::Reset() noexcept
{
    writeFrames_.store(0, std::memory_order_relaxed);
    readFrames_.store(0, std::memory_order_relaxed);
}

size_t FloatRingBuffer::ReadableFrames() const noexcept
{
    if (capacityFrames_ == 0) {
        return 0;
    }
    const uint64_t write = writeFrames_.load(std::memory_order_acquire);
    const uint64_t read = readFrames_.load(std::memory_order_acquire);
    return static_cast<size_t>(write - read);
}

size_t FloatRingBuffer::WritableFrames() const noexcept
{
    if (capacityFrames_ == 0) {
        return 0;
    }
    const uint64_t write = writeFrames_.load(std::memory_order_acquire);
    const uint64_t read = readFrames_.load(std::memory_order_acquire);
    const size_t used = static_cast<size_t>(write - read);
    return used >= capacityFrames_ ? 0 : capacityFrames_ - used;
}

size_t FloatRingBuffer::Push(const float* interleavedFrames, size_t frameCount) noexcept
{
    if (interleavedFrames == nullptr || frameCount == 0 || capacityFrames_ == 0) {
        return 0;
    }

    const uint64_t write = writeFrames_.load(std::memory_order_relaxed);
    const uint64_t read = readFrames_.load(std::memory_order_acquire);
    const size_t used = static_cast<size_t>(write - read);
    if (used >= capacityFrames_) {
        return 0;
    }

    const size_t freeFrames = capacityFrames_ - used;
    const size_t count = std::min(frameCount, freeFrames);
    const size_t mask = capacityFrames_ - 1;
    const size_t start = static_cast<size_t>(write) & mask;
    const size_t first = std::min(count, capacityFrames_ - start);

    std::memcpy(storage_.data() + start * channels_, interleavedFrames,
                first * channels_ * sizeof(float));
    if (count > first) {
        std::memcpy(storage_.data(), interleavedFrames + first * channels_,
                    (count - first) * channels_ * sizeof(float));
    }

    writeFrames_.store(write + count, std::memory_order_release);
    return count;
}

size_t FloatRingBuffer::Pop(float* interleavedDestination, size_t frameCount) noexcept
{
    if (interleavedDestination == nullptr || frameCount == 0 || capacityFrames_ == 0) {
        return 0;
    }

    const uint64_t read = readFrames_.load(std::memory_order_relaxed);
    const uint64_t write = writeFrames_.load(std::memory_order_acquire);
    const size_t used = static_cast<size_t>(write - read);
    if (used == 0) {
        return 0;
    }

    const size_t count = std::min(frameCount, used);
    const size_t mask = capacityFrames_ - 1;
    const size_t start = static_cast<size_t>(read) & mask;
    const size_t first = std::min(count, capacityFrames_ - start);

    std::memcpy(interleavedDestination, storage_.data() + start * channels_,
                first * channels_ * sizeof(float));
    if (count > first) {
        std::memcpy(interleavedDestination + first * channels_, storage_.data(),
                    (count - first) * channels_ * sizeof(float));
    }

    readFrames_.store(read + count, std::memory_order_release);
    return count;
}

} // namespace micmonitor
