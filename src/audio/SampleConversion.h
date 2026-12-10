#pragma once

#include "audio/AudioFormat.h"

#include <cstddef>
#include <cstdint>

namespace micmonitor {

// Raw sample codecs. All functions are allocation-free and real-time safe.

size_t BytesPerSample(SampleEncoding encoding) noexcept;

// Decodes a single sample to normalized float in [-1, 1).
float DecodeSample(const uint8_t* data, SampleEncoding encoding) noexcept;

// Encodes a normalized float; values outside [-1, 1] are clipped for PCM.
void EncodeSample(float value, SampleEncoding encoding, uint8_t* destination) noexcept;

// Encodes interleaved float frames into `encoding` (clipping as needed).
void EncodeInterleaved(const float* source, size_t frames, size_t channels,
                       SampleEncoding encoding, uint8_t* destination) noexcept;

} // namespace micmonitor
