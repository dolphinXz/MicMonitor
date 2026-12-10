#pragma once

#include <string>

namespace micmonitor {

// Sample encodings MicMonitor understands. WASAPI mix formats outside this set
// are rejected at stream setup with a diagnostic error instead of being
// misconverted.
enum class SampleEncoding {
    Float32,
    Pcm16,
    Pcm24,
    Pcm32,
};

struct AudioFormat {
    int sampleRate = 0;
    int channels = 0;
    SampleEncoding encoding = SampleEncoding::Float32;
    int bitsPerSample = 0; // container bits per sample

    bool IsValid() const noexcept
    {
        return sampleRate > 0 && channels > 0 && channels <= 32 && bitsPerSample > 0;
    }
};

// e.g. "48000 Hz / 2ch / float32". Control-thread helper (allocates).
std::wstring DescribeAudioFormat(const AudioFormat& format);

} // namespace micmonitor
