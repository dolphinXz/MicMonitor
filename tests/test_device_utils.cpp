// Unit tests for the pure (COM-free) device helpers.

#include "core/DeviceUtils.h"
#include "util/Text.h"

#include <cstdio>
#include <string>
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

bool EndsWith(const std::wstring& value, const wchar_t* suffix)
{
    const std::wstring tail(suffix);
    return value.size() >= tail.size() &&
           value.compare(value.size() - tail.size(), tail.size(), tail) == 0;
}

} // namespace

int main()
{
    using namespace micmonitor;
    namespace text = micmonitor::text;

    // --- FindDeviceById -----------------------------------------------------
    DeviceInfo mic;
    mic.id = L"{0.0.1.00000000}.{a1b2c3d4-mic}";
    mic.flow = eCapture;
    mic.friendlyName = L"麦克风 (USB Audio)";
    mic.adapterName = L"Realtek(R) Audio";

    DeviceInfo speaker;
    speaker.id = L"{0.0.0.00000000}.{a1b2c3d4-speaker}";
    speaker.flow = eRender;
    speaker.friendlyName = L"扬声器";

    const std::vector<DeviceInfo> devices{mic, speaker};

    Check(FindDeviceById(devices, mic.id) == &devices[0], "FindDeviceById finds capture device");
    Check(FindDeviceById(devices, speaker.id) == &devices[1], "FindDeviceById finds render device");
    Check(FindDeviceById(devices, L"{missing}") == nullptr, "FindDeviceById returns nullptr for unknown id");
    Check(FindDeviceById(devices, L"") == nullptr, "FindDeviceById returns nullptr for empty id");

    // --- BuildDeviceLabel ---------------------------------------------------
    Check(BuildDeviceLabel(mic) == L"麦克风 (USB Audio) (Realtek(R) Audio)",
          "label combines name and adapter");

    mic.isDefaultConsole = true;
    Check(BuildDeviceLabel(mic) == L"麦克风 (USB Audio) (Realtek(R) Audio) [默认]",
          "label marks console default");

    mic.isDefaultCommunications = true;
    Check(EndsWith(BuildDeviceLabel(mic), L" [默认] [通信默认]"),
          "label marks both defaults");

    DeviceInfo unnamed;
    unnamed.adapterName = L"USB Audio";
    Check(BuildDeviceLabel(unnamed) == L"(未命名设备) (USB Audio)",
          "label falls back for unnamed device");

    DeviceInfo sameName;
    sameName.friendlyName = L"扬声器";
    sameName.adapterName = L"扬声器";
    Check(BuildDeviceLabel(sameName) == L"扬声器", "label hides duplicated adapter name");

    DeviceInfo embedded;
    embedded.friendlyName = L"扬声器 (Realtek(R) Audio)";
    embedded.adapterName = L"Realtek(R) Audio";
    Check(BuildDeviceLabel(embedded) == L"扬声器 (Realtek(R) Audio)",
          "label hides adapter already embedded in friendly name");

    // --- DescribeMixFormat --------------------------------------------------
    DeviceMixFormat unknown;
    Check(DescribeMixFormat(unknown).empty(), "format is empty when unknown");

    DeviceMixFormat float48k{48000, 2, 32, true};
    Check(DescribeMixFormat(float48k) == L"48000 Hz / 2ch / float32", "format describes float mix");

    DeviceMixFormat pcm16{44100, 1, 16, false};
    Check(DescribeMixFormat(pcm16) == L"44100 Hz / 1ch / pcm16", "format describes pcm mix");

    // --- UTF-8 conversion ---------------------------------------------------
    const std::wstring sample = L"麦克风 🎤 – USB Audio";
    Check(text::ToWide(text::ToUtf8(sample)) == sample, "UTF-8 round trip preserves text");
    Check(text::ToUtf8(L"").empty(), "ToUtf8 handles empty string");
    Check(text::ToWide("").empty(), "ToWide handles empty string");

    if (g_failures == 0) {
        std::printf("\nAll tests passed.\n");
        return 0;
    }
    std::printf("\n%d test(s) failed.\n", g_failures);
    return 1;
}
