#pragma once

#ifdef _WIN32

#include "agent/AgentInputProtocol.h"

#include <QImage>
#include <QMutex>

#include <array>
#include <cstdint>

#include <windows.h>

namespace remote::host {

class WindowsSecureDesktopClient final {
  public:
    static WindowsSecureDesktopClient &instance();

    void configure(std::array<std::uint8_t, 32> nonce);
    [[nodiscard]] bool active();
    [[nodiscard]] QImage latestFrame();
    [[nodiscard]] bool sendInput(const remote::agent::AgentInputMessage &message);

  private:
    WindowsSecureDesktopClient() = default;
    ~WindowsSecureDesktopClient();
    WindowsSecureDesktopClient(const WindowsSecureDesktopClient &) = delete;
    WindowsSecureDesktopClient &operator=(const WindowsSecureDesktopClient &) = delete;

    [[nodiscard]] bool openLocked();
    void closeLocked();

    QMutex m_mutex;
    std::array<std::uint8_t, 32> m_nonce{};
    HANDLE m_mapping = nullptr;
    void *m_view = nullptr;
};

} // namespace remote::host

#endif
