#include "audio/SampleConversion.h"

#include <cmath>
#include <cstring>

namespace micmonitor {
namespace {

float ClampUnit(float value) noexcept
{
    if (!(value > -1.0f)) { // catches NaN
        return -1.0f;
    }
    if (value > 1.0f) {
        return 1.0f;
    }
    return value;
}

} // namespace

size_t BytesPerSample(SampleEncoding encoding) noexcept
{
    switch (encoding) {
    case SampleEncoding::Float32: return 4;
    case SampleEncoding::Pcm16: return 2;
    case SampleEncoding::Pcm24: return 3;
    case SampleEncoding::Pcm32: return 4;
    }
    return 0;
}

float DecodeSample(const uint8_t* data, SampleEncoding encoding) noexcept
{
    switch (encoding) {
    case SampleEncoding::Float32: {
        float value = 0.0f;
        std::memcpy(&value, data, sizeof(value));
        return value;
    }
    case SampleEncoding::Pcm16: {
        int16_t value = 0;
        std::memcpy(&value, data, sizeof(value));
        return static_cast<float>(value) / 32768.0f;
    }
    case SampleEncoding::Pcm24: {
        uint32_t raw = static_cast<uint32_t>(data[0]) |
                       (static_cast<uint32_t>(data[1]) << 8) |
                       (static_cast<uint32_t>(data[2]) << 16);
        int32_t value = (raw & 0x00800000u) != 0
                            ? static_cast<int32_t>(raw | 0xFF000000u)
                            : static_cast<int32_t>(raw);
        return static_cast<float>(value) / 8388608.0f;
    }
    case SampleEncoding::Pcm32: {
        int32_t value = 0;
        std::memcpy(&value, data, sizeof(value));
        return static_cast<float>(value) / 2147483648.0f;
    }
    }
    return 0.0f;
}

void EncodeSample(float value, SampleEncoding encoding, uint8_t* destination) noexcept
{
    switch (encoding) {
    case SampleEncoding::Float32: {
        std::memcpy(destination, &value, sizeof(value));
        return;
    }
    case SampleEncoding::Pcm16: {
        const float scaled = ClampUnit(value) * 32767.0f;
        int32_t sample = static_cast<int32_t>(std::lrintf(scaled));
        if (sample < -32768) sample = -32768;
        if (sample > 32767) sample = 32767;
        const int16_t narrowed = static_cast<int16_t>(sample);
        std::memcpy(destination, &narrowed, sizeof(narrowed));
        return;
    }
    case SampleEncoding::Pcm24: {
        const float scaled = ClampUnit(value) * 8388607.0f;
        int32_t sample = static_cast<int32_t>(std::lrintf(scaled));
        if (sample < -8388608) sample = -8388608;
        if (sample > 8388607) sample = 8388607;
        destination[0] = static_cast<uint8_t>(sample & 0xFF);
        destination[1] = static_cast<uint8_t>((sample >> 8) & 0xFF);
        destination[2] = static_cast<uint8_t>((sample >> 16) & 0xFF);
        return;
    }
    case SampleEncoding::Pcm32: {
        const float scaled = ClampUnit(value) * 2147483520.0f; // largest float below 2^31
        const int32_t sample = static_cast<int32_t>(std::lrintf(scaled));
        std::memcpy(destination, &sample, sizeof(sample));
        return;
    }
    }
}

void EncodeInterleaved(const float* source, size_t frames, size_t channels,
                       SampleEncoding encoding, uint8_t* destination) noexcept
{
    const size_t bytesPerSample = BytesPerSample(encoding);
    const size_t totalSamples = frames * channels;
    for (size_t i = 0; i < totalSamples; ++i) {
        EncodeSample(source[i], encoding, destination + i * bytesPerSample);
    }
}

} // namespace micmonitor
