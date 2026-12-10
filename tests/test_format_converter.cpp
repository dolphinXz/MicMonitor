// Unit tests for FormatConverter and the raw sample codecs.

#include "audio/FormatConverter.h"
#include "audio/SampleConversion.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

int g_failures = 0;

void Check(bool condition, const char* name)
{
    if (condition) {
        std::printf("[ OK ] %s\n", name);
    } else {
        ++g_failures;
        std::printf("[FAIL] %s\n", name);
    }
}

bool Near(float a, float b, float epsilon = 1e-6f)
{
    return std::fabs(a - b) <= epsilon;
}

micmonitor::AudioFormat MakeFormat(int rate, int channels,
                                   micmonitor::SampleEncoding encoding)
{
    micmonitor::AudioFormat format;
    format.sampleRate = rate;
    format.channels = channels;
    format.encoding = encoding;
    switch (encoding) {
    case micmonitor::SampleEncoding::Float32: format.bitsPerSample = 32; break;
    case micmonitor::SampleEncoding::Pcm16: format.bitsPerSample = 16; break;
    case micmonitor::SampleEncoding::Pcm24: format.bitsPerSample = 24; break;
    case micmonitor::SampleEncoding::Pcm32: format.bitsPerSample = 32; break;
    }
    return format;
}

} // namespace

int main()
{
    using namespace micmonitor;

    // --- Sample codecs ------------------------------------------------------
    {
        const uint8_t pcm16[] = {0x00, 0x40}; // 0x4000 == 0.5
        Check(Near(DecodeSample(pcm16, SampleEncoding::Pcm16), 0.5f),
              "DecodeSample pcm16");

        const uint8_t pcm24[] = {0x00, 0x00, 0x40}; // 0x400000 == 0.5
        Check(Near(DecodeSample(pcm24, SampleEncoding::Pcm24), 0.5f),
              "DecodeSample pcm24");

        const uint8_t pcm24neg[] = {0xFF, 0xFF, 0xFF}; // -1 LSB
        Check(Near(DecodeSample(pcm24neg, SampleEncoding::Pcm24),
                   -1.0f / 8388608.0f, 1e-9f),
              "DecodeSample pcm24 sign extension");

        const uint8_t pcm32[] = {0x00, 0x00, 0x00, 0x40}; // 0x40000000 == 0.5
        Check(Near(DecodeSample(pcm32, SampleEncoding::Pcm32), 0.5f),
              "DecodeSample pcm32");

        const float raw = 0.25f;
        uint8_t encoded[4]{};
        std::memcpy(encoded, &raw, sizeof(raw));
        Check(DecodeSample(encoded, SampleEncoding::Float32) == 0.25f,
              "DecodeSample float32");

        uint8_t out16[2]{};
        EncodeSample(2.0f, SampleEncoding::Pcm16, out16);
        int16_t clippedMax = 0;
        std::memcpy(&clippedMax, out16, sizeof(clippedMax));
        Check(clippedMax == 32767, "EncodeSample clips above +1");

        EncodeSample(-2.0f, SampleEncoding::Pcm16, out16);
        int16_t clippedMin = 0;
        std::memcpy(&clippedMin, out16, sizeof(clippedMin));
        Check(clippedMin == -32767, "EncodeSample clips below -1");

        uint8_t out24[3]{};
        EncodeSample(0.5f, SampleEncoding::Pcm24, out24);
        Check(out24[0] == 0x00 && out24[1] == 0x00 && out24[2] == 0x40,
              "EncodeSample pcm24 layout");
    }

    // --- Identity conversion (rate and channels unchanged) ------------------
    {
        FormatConverter converter;
        Check(converter.Init(MakeFormat(48000, 2, SampleEncoding::Float32), 48000, 2),
              "identity converter init");

        constexpr size_t kFrames = 256;
        std::vector<float> source(kFrames * 2);
        for (size_t i = 0; i < source.size(); ++i) {
            source[i] = static_cast<float>(i) * 0.001f;
        }
        std::vector<float> destination(kFrames * 2 + 8, -1.0f);

        Check(converter.Convert(reinterpret_cast<const uint8_t*>(source.data()),
                                kFrames, destination.data(), kFrames) == kFrames,
              "identity conversion produces one output frame per input frame");
        Check(std::memcmp(source.data(), destination.data(),
                          kFrames * 2 * sizeof(float)) == 0,
              "identity conversion is bit exact");

        // A second block must not repeat or drop the boundary frame.
        std::vector<float> source2(kFrames * 2);
        for (size_t i = 0; i < source2.size(); ++i) {
            source2[i] = 1.0f + static_cast<float>(i) * 0.001f;
        }
        std::vector<float> destination2(kFrames * 2 + 8, -1.0f);
        Check(converter.Convert(reinterpret_cast<const uint8_t*>(source2.data()),
                                kFrames, destination2.data(), kFrames) == kFrames,
              "second identity block has full length");
        Check(destination2[0] == source2[0] &&
                  destination2[kFrames * 2 - 1] == source2[kFrames * 2 - 1],
              "second identity block is bit exact");
    }

    // --- PCM16 -> float -----------------------------------------------------
    {
        FormatConverter converter;
        Check(converter.Init(MakeFormat(48000, 1, SampleEncoding::Pcm16), 48000, 1),
              "pcm16 converter init");

        const int16_t pcm[] = {16384, -16384, 0};
        float destination[4]{};
        const size_t produced = converter.Convert(
            reinterpret_cast<const uint8_t*>(pcm), 3, destination, 3);
        Check(produced == 3 && Near(destination[0], 0.5f) &&
                  Near(destination[1], -0.5f) && Near(destination[2], 0.0f),
              "pcm16 decodes to float");
    }

    // --- Channel mapping ----------------------------------------------------
    {
        FormatConverter toStereo;
        Check(toStereo.Init(MakeFormat(48000, 1, SampleEncoding::Float32), 48000, 2),
              "mono->stereo init");
        const float mono[] = {0.25f, 0.5f};
        float stereo[8]{};
        Check(toStereo.Convert(reinterpret_cast<const uint8_t*>(mono), 2, stereo, 2) == 2,
              "mono->stereo frame count");
        Check(Near(stereo[0], 0.25f) && Near(stereo[1], 0.25f) &&
                  Near(stereo[2], 0.5f) && Near(stereo[3], 0.5f),
              "mono->stereo replicates each frame");

        FormatConverter toMono;
        Check(toMono.Init(MakeFormat(48000, 2, SampleEncoding::Float32), 48000, 1),
              "stereo->mono init");
        const float interleaved[] = {0.5f, -0.5f, 0.2f, 0.4f};
        float downmixed[4]{};
        Check(toMono.Convert(reinterpret_cast<const uint8_t*>(interleaved), 2,
                             downmixed, 2) == 2,
              "stereo->mono frame count");
        Check(Near(downmixed[0], 0.0f) && Near(downmixed[1], 0.3f),
              "stereo->mono averages channels");
    }

    // --- Resampling ---------------------------------------------------------
    {
        FormatConverter down;
        Check(down.Init(MakeFormat(48000, 1, SampleEncoding::Float32), 24000, 1),
              "48k->24k converter init");
        std::vector<float> source(1000);
        for (size_t i = 0; i < source.size(); ++i) {
            source[i] = static_cast<float>(i);
        }
        std::vector<float> destination(1000, -1.0f);
        const size_t produced = down.Convert(
            reinterpret_cast<const uint8_t*>(source.data()), source.size(),
            destination.data(), destination.size());
        Check(produced == 500, "48k->24k halves the frame count");
        Check(destination[0] == 0.0f && destination[1] == 2.0f &&
                  destination[499] == 998.0f,
              "48k->24k keeps every second frame");

        FormatConverter up;
        Check(up.Init(MakeFormat(24000, 1, SampleEncoding::Float32), 48000, 1),
              "24k->48k converter init");
        std::vector<float> sourceUp(100);
        for (size_t i = 0; i < sourceUp.size(); ++i) {
            sourceUp[i] = static_cast<float>(i % 2); // 0,1,0,1,...
        }
        std::vector<float> destinationUp(400, -1.0f);
        const size_t producedUp = up.Convert(
            reinterpret_cast<const uint8_t*>(sourceUp.data()), sourceUp.size(),
            destinationUp.data(), destinationUp.size());
        Check(producedUp == 199, "24k->48k first block length");
        Check(Near(destinationUp[0], 0.0f) && Near(destinationUp[1], 0.5f) &&
                  Near(destinationUp[2], 1.0f) && Near(destinationUp[3], 0.5f),
              "24k->48k linearly interpolates");

        // Continuity across the block boundary.
        std::vector<float> destinationUp2(400, -1.0f);
        const size_t producedUp2 = up.Convert(
            reinterpret_cast<const uint8_t*>(sourceUp.data()), sourceUp.size(),
            destinationUp2.data(), destinationUp2.size());
        Check(producedUp2 >= 199 && producedUp2 <= 200,
              "24k->48k second block keeps the long-term ratio");
    }

    // --- Clock-drift ratio factor -------------------------------------------
    {
        std::vector<float> source(1000, 0.25f);

        FormatConverter faster; // consumes more source frames per output frame
        Check(faster.Init(MakeFormat(48000, 1, SampleEncoding::Float32), 48000, 1),
              "ratio factor converter init");
        faster.SetRatioFactor(1.01);
        Check(Near(faster.RatioFactor(), 1.01), "ratio factor is stored");
        std::vector<float> destination(1200, -1.0f);
        Check(faster.Convert(reinterpret_cast<const uint8_t*>(source.data()),
                             source.size(), destination.data(),
                             destination.size()) == 990,
              "ratio factor above 1 reduces produced frames");

        FormatConverter slower;
        Check(slower.Init(MakeFormat(48000, 1, SampleEncoding::Float32), 48000, 1),
              "ratio factor converter init 2");
        slower.SetRatioFactor(0.99);
        std::vector<float> destination2(1200, -1.0f);
        Check(slower.Convert(reinterpret_cast<const uint8_t*>(source.data()),
                             source.size(), destination2.data(),
                             destination2.size()) == 1010,
              "ratio factor below 1 increases produced frames");

        slower.SetRatioFactor(1000.0); // out of range -> ignored
        Check(Near(slower.RatioFactor(), 0.99), "out-of-range ratio factor is ignored");
    }

    // --- Unsupported configurations -----------------------------------------
    {
        FormatConverter converter;
        Check(!converter.Init(MakeFormat(48000, 9, SampleEncoding::Float32), 48000, 2),
              "Init rejects more than 8 source channels");
        Check(!converter.Init(MakeFormat(48000, 2, SampleEncoding::Float32), 48000, 0),
              "Init rejects zero destination channels");
        Check(!converter.Init(MakeFormat(0, 2, SampleEncoding::Float32), 48000, 2),
              "Init rejects invalid sample rate");
    }

    if (g_failures == 0) {
        std::printf("\nAll format converter tests passed.\n");
        return 0;
    }
    std::printf("\n%d format converter test(s) failed.\n", g_failures);
    return 1;
}
