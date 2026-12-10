#pragma once

#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <memory>
#include <string>
#include <vector>

namespace micmonitor {

struct DeviceChangeEvent {
    enum class Kind {
        Added,
        Removed,
        StateChanged,
        DefaultChanged,
    };

    Kind kind = Kind::StateChanged;
    std::wstring deviceId;          // endpoint the event refers to
    unsigned long newState = 0;     // DEVICE_STATE_* for StateChanged
    EDataFlow flow = eRender;       // for DefaultChanged
    ERole role = eConsole;          // for DefaultChanged
    std::wstring defaultDeviceId;   // for DefaultChanged
};

// Watches WASAPI endpoint notifications via IMMNotificationClient.
//
// Callbacks are delivered on COM worker threads; they only enqueue plain data
// under a mutex and never block. The control thread drains them with
// ConsumeEvents(). COM must be initialized on the thread calling Start/Stop.
class DeviceChangeMonitor {
public:
    DeviceChangeMonitor();
    ~DeviceChangeMonitor();

    DeviceChangeMonitor(const DeviceChangeMonitor&) = delete;
    DeviceChangeMonitor& operator=(const DeviceChangeMonitor&) = delete;

    bool Start(std::wstring& error);
    void Stop();

    std::vector<DeviceChangeEvent> ConsumeEvents();

    struct State; // public so the file-local COM sink can name it

private:
    std::shared_ptr<State> state_;
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator_;
    Microsoft::WRL::ComPtr<IMMNotificationClient> sink_;
};

} // namespace micmonitor
