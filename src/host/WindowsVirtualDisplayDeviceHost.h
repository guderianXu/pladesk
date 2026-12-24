#pragma once

#if !defined(Q_OS_WIN) && !defined(_WIN32)
#error WindowsVirtualDisplayDeviceHost is Windows-only
#endif

#include <windows.h>

#include <atomic>

namespace remote::host {

// Owns the software PnP device for the lifetime of RemoteHostService. The
// signed UMDF/IddCx package must already be present in the Driver Store.
class WindowsVirtualDisplayDeviceHost final {
  public:
    WindowsVirtualDisplayDeviceHost() noexcept;
    ~WindowsVirtualDisplayDeviceHost();

    WindowsVirtualDisplayDeviceHost(const WindowsVirtualDisplayDeviceHost &) = delete;
    WindowsVirtualDisplayDeviceHost &operator=(const WindowsVirtualDisplayDeviceHost &) = delete;

    [[nodiscard]] bool start(DWORD timeoutMs = 10'000) noexcept;
    void stop() noexcept;
    [[nodiscard]] HRESULT lastResult() const noexcept;

  private:
    static void WINAPI creationCallback(void *device, HRESULT result, void *context,
                                        PCWSTR instanceId) noexcept;

    HANDLE m_createdEvent{};
    HMODULE m_library{};
    void *m_device{};
    void(WINAPI *m_close)(void *){};
    std::atomic<HRESULT> m_result{E_PENDING};
};

} // namespace remote::host
