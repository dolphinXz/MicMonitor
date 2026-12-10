#include "audio/FormatConverter.h"

#include "audio/SampleConversion.h"

#include <cmath>
#include <cstring>

namespace micmonitor {

bool FormatConverter::Init(const AudioFormat& source, int destinationSampleRate,
                           int destinationChannels)
{
    initialized_ = false;

    if (!source.IsValid() || source.channels > kMaxChannels) {
        return false;
    }
    if (destinationSampleRate <= 0 || destinationChannels < 1 ||
        destinationChannels > kMaxChannels) {
        return false;
    }

    sourceBytesPerSample_ = BytesPerSample(source.encoding);
    if (sourceBytesPerSample_ == 0) {
        return false;
    }
    sourceFrameBytes_ = sourceBytesPerSample_ * static_cast<size_t>(source.channels);

    source_ = source;
    destinationChannels_ = destinationChannels;
    baseFramesPerOutputFrame_ = static_cast<double>(source.sampleRate) /
                                static_cast<double>(destinationSampleRate);
    if (!(baseFramesPerOutputFrame_ > 0.0)) {
        return false;
    }
    ratioFactor_ = 1.0;
    framesPerOutputFrame_ = baseFramesPerOutputFrame_;

    Reset();
    initialized_ = true;
    return true;
}

void FormatConverter::Reset() noexcept
{
    position_ = 0.0;
    ratioFactor_ = 1.0;
    framesPerOutputFrame_ = baseFramesPerOutputFrame_;
    std::memset(previousFrame_, 0, sizeof(previousFrame_));
}

void FormatConverter::SetRatioFactor(double factor) noexcept
{
    if (!(factor >= 0.25) || factor > 4.0) {
        return;
    }
    ratioFactor_ = factor;
    framesPerOutputFrame_ = baseFramesPerOutputFrame_ * ratioFactor_;
}

size_t FormatConverter::MaxOutputFrames(size_t sourceFrames) const noexcept
{
    if (!initialized_ || sourceFrames == 0) {
        return 0;
    }
    const double estimate =
        static_cast<double>(sourceFrames) / framesPerOutputFrame_ + 3.0;
    return static_cast<size_t>(estimate);
}

size_t FormatConverter::Convert(const uint8_t* sourceData, size_t sourceFrames,
                                float* destinationInterleaved,
                                size_t dstCapacityFrames) noexcept
{
    if (!initialized_ || sourceData == nullptr || destinationInterleaved == nullptr ||
        sourceFrames == 0 || dstCapacityFrames == 0) {
        return 0;
    }

    const long frameCount = static_cast<long>(sourceFrames);
    size_t produced = 0;

    while (produced < dstCapacityFrames) {
        const long index = static_cast<long>(std::floor(position_));
        const double fraction = position_ - static_cast<double>(index);

        if (index >= frameCount || index < -1) {
            break;
        }
        // Interpolation needs the next source frame unless we sit exactly on one.
        if (fraction != 0.0 && index + 1 >= frameCount) {
            break;
        }

        float frame[kMaxChannels]{};
        if (index < 0) {
            std::memcpy(frame, previousFrame_, static_cast<size_t>(destinationChannels_) * sizeof(float));
        } else {
            DecodeFrame(sourceData + static_cast<size_t>(index) * sourceFrameBytes_, frame);
        }

        if (fraction != 0.0) {
            float next[kMaxChannels]{};
            DecodeFrame(sourceData + static_cast<size_t>(index + 1) * sourceFrameBytes_, next);
            const float t = static_cast<float>(fraction);
            for (int c = 0; c < destinationChannels_; ++c) {
                frame[c] += (next[c] - frame[c]) * t;
            }
        }

        std::memcpy(destinationInterleaved + produced * static_cast<size_t>(destinationChannels_),
                    frame, static_cast<size_t>(destinationChannels_) * sizeof(float));
        ++produced;
        position_ += framesPerOutputFrame_;
    }

    // Rebase the timeline onto the next block and keep its last frame so linear
    // interpolation across the block boundary stays continuous.
    position_ -= static_cast<double>(sourceFrames);

    float lastFrame[kMaxChannels]{};
    DecodeFrame(sourceData + (sourceFrames - 1) * sourceFrameBytes_, lastFrame);
    std::memcpy(previousFrame_, lastFrame,
                static_cast<size_t>(destinationChannels_) * sizeof(float));

    return produced;
}

void FormatConverter::DecodeFrame(const uint8_t* frame, float* destinationFrame) const noexcept
{
    float raw[kMaxChannels]{};
    const int sourceChannels = source_.channels;
    for (int channel = 0; channel < sourceChannels; ++channel) {
        raw[channel] = DecodeSample(
            frame + static_cast<size_t>(channel) * sourceBytesPerSample_, source_.encoding);
    }

    if (sourceChannels == destinationChannels_) {
        std::memcpy(destinationFrame, raw,
                    static_cast<size_t>(destinationChannels_) * sizeof(float));
    } else if (sourceChannels == 1) {
        for (int channel = 0; channel < destinationChannels_; ++channel) {
            destinationFrame[channel] = raw[0];
        }
    } else if (destinationChannels_ == 1) {
        float sum = 0.0f;
        for (int channel = 0; channel < sourceChannels; ++channel) {
            sum += raw[channel];
        }
        destinationFrame[0] = sum / static_cast<float>(sourceChannels);
    } else {
        const int common =
            sourceChannels < destinationChannels_ ? sourceChannels : destinationChannels_;
        std::memcpy(destinationFrame, raw, static_cast<size_t>(common) * sizeof(float));
        for (int channel = common; channel < destinationChannels_; ++channel) {
            destinationFrame[channel] = 0.0f;
        }
    }
}

} // namespace micmonitor
