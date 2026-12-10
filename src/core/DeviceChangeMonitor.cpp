// IMMNotificationClient / MMDevice GUID symbols instantiated locally (MinGW).
#define INITGUID

#include "core/DeviceChangeMonitor.h"

#include "util/HResult.h"

#include <atomic>
#include <mutex>
#include <new>
#include <utility>

namespace micmonitor {

struct DeviceChangeMonitor::State {
    std::mutex mutex;
    std::vector<DeviceChangeEvent> events;

    void Push(DeviceChangeEvent event) noexcept
    {
        try {
            const std::lock_guard<std::mutex> lock(mutex);
            events.push_back(std::move(event));
        } catch (...) {
            // Callbacks are COM entry points; never let exceptions escape.
        }
    }
};

namespace {

class NotificationSink final : public IMMNotificationClient {
public:
    explicit NotificationSink(std::shared_ptr<DeviceChangeMonitor::State> state)
        : state_(std::move(state))
    {
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override
    {
        if (ppvObject == nullptr) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IMMNotificationClient) {
            *ppvObject = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++refCount_;
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG count = --refCount_;
        if (count == 0) {
            delete this;
        }
        return count;
    }

    // IMMNotificationClient
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR deviceId,
                                                   DWORD newState) override
    {
        DeviceChangeEvent event;
        event.kind = DeviceChangeEvent::Kind::StateChanged;
        if (deviceId != nullptr) {
            event.deviceId = deviceId;
        }
        event.newState = newState;
        state_->Push(std::move(event));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR deviceId) override
    {
        DeviceChangeEvent event;
        event.kind = DeviceChangeEvent::Kind::Added;
        if (deviceId != nullptr) {
            event.deviceId = deviceId;
        }
        state_->Push(std::move(event));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR deviceId) override
    {
        DeviceChangeEvent event;
        event.kind = DeviceChangeEvent::Kind::Removed;
        if (deviceId != nullptr) {
            event.deviceId = deviceId;
        }
        state_->Push(std::move(event));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role,
                                                     LPCWSTR defaultDeviceId) override
    {
        DeviceChangeEvent event;
        event.kind = DeviceChangeEvent::Kind::DefaultChanged;
        event.flow = flow;
        event.role = role;
        if (defaultDeviceId != nullptr) {
            event.defaultDeviceId = defaultDeviceId;
        }
        state_->Push(std::move(event));
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR /*deviceId*/,
                                                     const PROPERTYKEY /*key*/) override
    {
        return S_OK; // not relevant for this application
    }

private:
    std::atomic<ULONG> refCount_{1};
    std::shared_ptr<DeviceChangeMonitor::State> state_;
};

} // namespace

DeviceChangeMonitor::DeviceChangeMonitor()
    : state_(std::make_shared<State>())
{
}

DeviceChangeMonitor::~DeviceChangeMonitor()
{
    Stop();
}

bool DeviceChangeMonitor::Start(std::wstring& error)
{
    if (sink_ != nullptr) {
        return true;
    }

    HRESULT hr = ::CoCreateInstance(
        CLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, IID_IMMDeviceEnumerator,
        reinterpret_cast<void**>(enumerator_.ReleaseAndGetAddressOf()));
    if (FAILED(hr) || enumerator_ == nullptr) {
        error = L"创建设备枚举器失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    auto* sink = new (std::nothrow) NotificationSink(state_);
    if (sink == nullptr) {
        error = L"内存不足，无法注册设备变化监听";
        enumerator_.Reset();
        return false;
    }

    hr = enumerator_->RegisterEndpointNotificationCallback(sink);
    if (FAILED(hr)) {
        sink->Release();
        enumerator_.Reset();
        error = L"注册设备变化监听失败 (" + text::DescribeHResult(hr) + L")";
        return false;
    }

    sink_ = sink; // ComPtr takes its own reference
    sink->Release();
    return true;
}

void DeviceChangeMonitor::Stop()
{
    if (enumerator_ != nullptr && sink_ != nullptr) {
        enumerator_->UnregisterEndpointNotificationCallback(sink_.Get());
    }
    sink_.Reset();
    enumerator_.Reset();
}

std::vector<DeviceChangeEvent> DeviceChangeMonitor::ConsumeEvents()
{
    std::vector<DeviceChangeEvent> events;
    if (state_ == nullptr) {
        return events;
    }
    const std::lock_guard<std::mutex> lock(state_->mutex);
    events.swap(state_->events);
    return events;
}

} // namespace micmonitor
