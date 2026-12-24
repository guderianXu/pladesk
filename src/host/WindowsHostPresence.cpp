#include "host/WindowsHostPresence.h"

#ifdef _WIN32

namespace remote::host {

WindowsAgentHostPresence::~WindowsAgentHostPresence() {
    if (m_mutex)
        CloseHandle(m_mutex);
}

bool WindowsAgentHostPresence::acquire() noexcept {
    if (m_mutex)
        return true;
    m_mutex = CreateMutexW(nullptr, TRUE, MutexName);
    if (!m_mutex)
        return false;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(m_mutex);
        m_mutex = nullptr;
        return false;
    }
    return true;
}

bool WindowsAgentHostPresence::isRunning() noexcept {
    HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, MutexName);
    if (!mutex)
        return false;
    CloseHandle(mutex);
    return true;
}

bool WindowsAgentHostPresence::isServiceRunning() noexcept {
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager)
        return false;
    SC_HANDLE service = OpenServiceW(manager, L"RemoteHostService", SERVICE_QUERY_STATUS);
    if (!service) {
        CloseServiceHandle(manager);
        return false;
    }
    SERVICE_STATUS_PROCESS status{};
    DWORD bytes = 0;
    const bool queried =
        QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&status),
                             sizeof(status), &bytes) != FALSE;
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return queried && (status.dwCurrentState == SERVICE_RUNNING ||
                       status.dwCurrentState == SERVICE_START_PENDING);
}

} // namespace remote::host

#endif
