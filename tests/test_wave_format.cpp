// Unit tests for WAVEFORMATEX -> AudioFormat mapping.

#include "audio/WaveFormatUtil.h"

#include <cstdio>
#include <string>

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

micmonitor::AudioFormat Parse(const WAVEFORMATEX& wave, bool& ok, std::wstring* error = nullptr)
{
    micmonitor::AudioFormat format;
    ok = micmonitor::TryAudioFormatFromWaveFormat(&wave, format, error);
    return format;
}

WAVEFORMATEX MakePcm(int channels, int rate, int bits)
{
    WAVEFORMATEX wave{};
    wave.wFormatTag = WAVE_FORMAT_PCM;
    wave.nChannels = static_cast<WORD>(channels);
    wave.nSamplesPerSec = static_cast<DWORD>(rate);
    wave.wBitsPerSample = static_cast<WORD>(bits);
    wave.nBlockAlign = static_cast<WORD>(channels * bits / 8);
    wave.nAvgBytesPerSec = wave.nSamplesPerSec * wave.nBlockAlign;
    wave.cbSize = 0;
    return wave;
}

WAVEFORMATEXTENSIBLE MakeExtensible(int channels, int rate, int bits, int subtype)
{
    WAVEFORMATEXTENSIBLE wave{};
    wave.Format = MakePcm(channels, rate, bits);
    wave.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wave.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wave.Samples.wValidBitsPerSample = static_cast<WORD>(bits);
    wave.dwChannelMask = channels == 1 ? 4u : 3u;
    wave.SubFormat.Data1 = static_cast<unsigned long>(subtype);
    return wave;
}

} // namespace

int main()
{
    using namespace micmonitor;

    bool ok = false;
    std::wstring error;

    {
        const WAVEFORMATEX wave = MakePcm(2, 48000, 16);
        const AudioFormat format = Parse(wave, ok);
        Check(ok, "pcm16 mix format is accepted");
        Check(format.sampleRate == 48000 && format.channels == 2 &&
                  format.encoding == SampleEncoding::Pcm16 &&
                  format.bitsPerSample == 16,
              "pcm16 mix format fields");
    }

    {
        const WAVEFORMATEX wave = MakePcm(2, 48000, 24);
        const AudioFormat format = Parse(wave, ok);
        Check(ok && format.encoding == SampleEncoding::Pcm24,
              "packed pcm24 mix format is accepted");
        Check(format.sampleRate == 48000 && format.channels == 2,
              "packed pcm24 fields");
    }

    {
        const WAVEFORMATEX wave = MakePcm(1, 44100, 32);
        const AudioFormat format = Parse(wave, ok);
        Check(ok && format.encoding == SampleEncoding::Pcm32,
              "pcm32 mix format is accepted");
    }

    {
        const WAVEFORMATEXTENSIBLE wave =
            MakeExtensible(2, 48000, 32, WAVE_FORMAT_IEEE_FLOAT);
        const AudioFormat format =
            Parse(*reinterpret_cast<const WAVEFORMATEX*>(&wave), ok);
        Check(ok && format.encoding == SampleEncoding::Float32,
              "extensible float32 mix format is accepted");
        Check(format.sampleRate == 48000 && format.channels == 2,
              "extensible float32 fields");
    }

    {
        const WAVEFORMATEXTENSIBLE wave =
            MakeExtensible(6, 44100, 16, WAVE_FORMAT_PCM);
        const AudioFormat format =
            Parse(*reinterpret_cast<const WAVEFORMATEX*>(&wave), ok);
        Check(ok && format.encoding == SampleEncoding::Pcm16 && format.channels == 6,
              "extensible pcm16 multi-channel mix format is accepted");
    }

    {
        const WAVEFORMATEX wave = MakePcm(2, 48000, 8);
        const AudioFormat format = Parse(wave, ok, &error);
        Check(!ok && !error.empty(), "8-bit pcm is rejected with a message");
    }

    {
        WAVEFORMATEX wave = MakePcm(2, 48000, 16);
        wave.nBlockAlign = 2; // deliberately wrong for 2 channels
        Parse(wave, ok, &error);
        Check(!ok && !error.empty(), "blockAlign mismatch is rejected");
    }

    {
        WAVEFORMATEX wave = MakePcm(2, 48000, 64);
        Parse(wave, ok, &error);
        Check(!ok, "unknown bit depth is rejected");
    }

    {
        WAVEFORMATEX wave{};
        Parse(wave, ok, &error);
        Check(!ok, "empty format is rejected");
    }

    if (g_failures == 0) {
        std::printf("\nAll wave format tests passed.\n");
        return 0;
    }
    std::printf("\n%d wave format test(s) failed.\n", g_failures);
    return 1;
}
