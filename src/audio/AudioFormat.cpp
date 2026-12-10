#include "audio/AudioFormat.h"

namespace micmonitor {

std::wstring DescribeAudioFormat(const AudioFormat& format)
{
    if (!format.IsValid()) {
        return L"(未知格式)";
    }

    const wchar_t* encoding = L"unknown";
    switch (format.encoding) {
    case SampleEncoding::Float32: encoding = L"float32"; break;
    case SampleEncoding::Pcm16: encoding = L"pcm16"; break;
    case SampleEncoding::Pcm24: encoding = L"pcm24"; break;
    case SampleEncoding::Pcm32: encoding = L"pcm32"; break;
    }

    return std::to_wstring(format.sampleRate) + L" Hz / " +
           std::to_wstring(format.channels) + L"ch / " + encoding;
}

} // namespace micmonitor
