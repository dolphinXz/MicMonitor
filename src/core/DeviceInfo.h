#pragma once

#include <string>

#include <mmdeviceapi.h>

namespace micmonitor {

// Mix format currently configured for the endpoint (from IAudioClient::GetMixFormat).
// Zeroed values mean the format could not be queried; enumeration still succeeds.
struct DeviceMixFormat {
    int sampleRate = 0;
    int channelCount = 0;
    int bitsPerSample = 0;
    bool isFloat = false;
};

// Plain data snapshot of a WASAPI endpoint. Deliberately contains no COM
// pointers so it can be copied freely across threads and tested in isolation.
struct DeviceInfo {
    std::wstring id;            // IMMDevice::GetId(), stable endpoint id
    std::wstring friendlyName;  // e.g. "麦克风 (USB Audio)"
    std::wstring adapterName;   // e.g. "Realtek(R) Audio"
    EDataFlow flow = eRender;
    bool isDefaultConsole = false;
    bool isDefaultCommunications = false;
    DeviceMixFormat mixFormat;
};

} // namespace micmonitor
