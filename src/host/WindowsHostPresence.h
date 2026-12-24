#pragma once

#ifdef _WIN32
#include <windows.h>
#endif

namespace remote::host {

#ifdef _WIN32

class WindowsAgentHostPresence final {
  public:
    static constexpr wchar_t MutexName[] = L"Local\\RemoteHost.AgentDaemon.v1";

    WindowsAgentHostPresence() = default;
    ~WindowsAgentHostPresence();
    WindowsAgentHostPresence(const WindowsAgentHostPresence &) = delete;
    WindowsAgentHostPresence &operator=(const WindowsAgentHostPresence &) = delete;

    [[nodiscard]] bool acquire() noexcept;
    [[nodiscard]] static bool isRunning() noexcept;
    [[nodiscard]] static bool isServiceRunning() noexcept;

  private:
    HANDLE m_mutex = nullptr;
};

#endif

} // namespace remote::host
