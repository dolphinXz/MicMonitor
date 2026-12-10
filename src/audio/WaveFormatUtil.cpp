#include "audio/WaveFormatUtil.h"

namespace micmonitor {
namespace {

bool IsFloatSubFormat(const GUID& subFormat)
{
    return subFormat.Data1 == WAVE_FORMAT_IEEE_FLOAT;
}

bool IsPcmSubFormat(const GUID& subFormat)
{
    return subFormat.Data1 == WAVE_FORMAT_PCM;
}

void SetError(std::wstring* error, const std::wstring& message)
{
    if (error != nullptr) {
        *error = message;
    }
}

} // namespace

bool TryAudioFormatFromWaveFormat(const WAVEFORMATEX* waveFormat, AudioFormat& out,
                                  std::wstring* error)
{
    out = AudioFormat{};

    if (waveFormat == nullptr) {
        SetError(error, L"混音格式为空");
        return false;
    }
    if (waveFormat->nChannels == 0 || waveFormat->nSamplesPerSec == 0 ||
        waveFormat->nBlockAlign == 0) {
        SetError(error, L"混音格式参数无效");
        return false;
    }

    bool isFloat = waveFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    bool isPcm = waveFormat->wFormatTag == WAVE_FORMAT_PCM;

    if (waveFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        if (waveFormat->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
            SetError(error, L"WAVEFORMATEXTENSIBLE 描述不完整");
            return false;
        }
        const auto* extended = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(waveFormat);
        isFloat = IsFloatSubFormat(extended->SubFormat);
        isPcm = IsPcmSubFormat(extended->SubFormat);
    }

    SampleEncoding encoding = SampleEncoding::Float32;
    size_t bytesPerSample = 0;

    if (isFloat && waveFormat->wBitsPerSample == 32) {
        encoding = SampleEncoding::Float32;
        bytesPerSample = 4;
    } else if (isPcm) {
        switch (waveFormat->wBitsPerSample) {
        case 16: encoding = SampleEncoding::Pcm16; bytesPerSample = 2; break;
        case 24: encoding = SampleEncoding::Pcm24; bytesPerSample = 3; break;
        case 32: encoding = SampleEncoding::Pcm32; bytesPerSample = 4; break;
        default:
            SetError(error, L"不支持的 PCM 位深: " +
                                std::to_wstring(waveFormat->wBitsPerSample) + L" bit");
            return false;
        }
    } else {
        SetError(error, L"不支持的音频格式 (wFormatTag=" +
                            std::to_wstring(waveFormat->wFormatTag) + L", " +
                            std::to_wstring(waveFormat->wBitsPerSample) + L" bit)");
        return false;
    }

    const size_t expectedBlockAlign =
        bytesPerSample * static_cast<size_t>(waveFormat->nChannels);
    if (static_cast<size_t>(waveFormat->nBlockAlign) != expectedBlockAlign) {
        SetError(error, L"blockAlign 与声道数/位深不一致");
        return false;
    }

    out.sampleRate = static_cast<int>(waveFormat->nSamplesPerSec);
    out.channels = static_cast<int>(waveFormat->nChannels);
    out.encoding = encoding;
    out.bitsPerSample = static_cast<int>(waveFormat->wBitsPerSample);
    return true;
}

} // namespace micmonitor
