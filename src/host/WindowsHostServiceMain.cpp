#include "host/WindowsHostIpc.h"
#include "host/WindowsHostSessionSelector.h"
#include "host/WindowsHostStateMachine.h"
#include "host/WindowsVirtualDisplayDeviceHost.h"

#include <bcrypt.h>
#include <shellapi.h>
#include <userenv.h>
#include <windows.h>
#include <wtsapi32.h>

#include <array>
#include <cstdio>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr wchar_t ServiceName[] = L"RemoteHostService";
constexpr DWORD ReconcileIntervalMs = 10'000;
constexpr auto WtsSessionInfoEx = static_cast<WTS_INFO_CLASS>(25);
constexpr LONG WtsSessionStateLocked = 0;
struct WtsInfoExLevel1Prefix {
    ULONG sessionId;
    WTS_CONNECTSTATE_CLASS sessionState;
    LONG sessionFlags;
};
struct WtsInfoExPrefix {
    DWORD level;
    WtsInfoExLevel1Prefix level1;
};

void serviceLog(const std::wstring_view message, const DWORD error = ERROR_SUCCESS) noexcept {
    std::array<wchar_t, 32768> programData{};
    const DWORD length = GetEnvironmentVariableW(L"ProgramData", programData.data(),
                                                 static_cast<DWORD>(programData.size()));
    if (length == 0 || length >= programData.size())
        return;
    std::wstring directory(programData.data(), length);
    directory += L"\\PlaDesk";
    if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return;
    const std::wstring path = directory + L"\\host-service.log";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;

    SYSTEMTIME time{};
    GetSystemTime(&time);
    std::array<wchar_t, 64> timestamp{};
    std::swprintf(timestamp.data(), timestamp.size(), L"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ ",
                  time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond,
                  time.wMilliseconds);
    std::wstring line(timestamp.data());
    line.append(message);
    if (error != ERROR_SUCCESS)
        line += L" (error " + std::to_wstring(error) + L")";
    line += L"\r\n";
    const int utf8Length = WideCharToMultiByte(
        CP_UTF8, 0, line.data(), static_cast<int>(line.size()), nullptr, 0, nullptr, nullptr);
    if (utf8Length > 0) {
        std::string utf8(static_cast<std::size_t>(utf8Length), '\0');
        WideCharToMultiByte(CP_UTF8, 0, line.data(), static_cast<int>(line.size()), utf8.data(),
                            utf8Length, nullptr, nullptr);
        DWORD written = 0;
        WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    }
    CloseHandle(file);
}

const wchar_t *desktopName(const remote::host::WindowsHostDesktopKind desktop) noexcept {
    return desktop == remote::host::WindowsHostDesktopKind::Winlogon ? L"Winlogon" : L"Default";
}

const wchar_t *ipcErrorName(const remote::host::WindowsHostIpcError error) noexcept {
    using Error = remote::host::WindowsHostIpcError;
    switch (error) {
    case Error::None:
        return L"None";
    case Error::InvalidExpectedIdentity:
        return L"InvalidExpectedIdentity";
    case Error::InvalidPacket:
        return L"InvalidPacket";
    case Error::WrongRole:
        return L"WrongRole";
    case Error::ProcessIdMismatch:
        return L"ProcessIdMismatch";
    case Error::SessionIdMismatch:
        return L"SessionIdMismatch";
    case Error::CreatorMismatch:
        return L"CreatorMismatch";
    case Error::NonceMismatch:
        return L"NonceMismatch";
    case Error::TokenSidMismatch:
        return L"TokenSidMismatch";
    case Error::ElevationMismatch:
        return L"ElevationMismatch";
    case Error::PipeCreateFailed:
        return L"PipeCreateFailed";
    case Error::PipeConnectFailed:
        return L"PipeConnectFailed";
    case Error::PeerIdentityUnavailable:
        return L"PeerIdentityUnavailable";
    case Error::ImpersonationFailed:
        return L"ImpersonationFailed";
    case Error::PeerTokenUnavailable:
        return L"PeerTokenUnavailable";
    case Error::ReadFailed:
        return L"ReadFailed";
    case Error::WriteFailed:
        return L"WriteFailed";
    }
    return L"Unknown";
}

class ServiceRuntime final {
  public:
    [[nodiscard]] bool initialise(const HANDLE stopEvent) noexcept {
        m_stopEvent = stopEvent;
        if (!randomNonce(&m_bridgeNonce))
            return false;
        if (m_virtualDisplay.start()) {
            serviceLog(L"PlaDesk virtual display device ready");
        } else {
            serviceLog(L"PlaDesk virtual display device unavailable",
                       static_cast<DWORD>(m_virtualDisplay.lastResult()));
        }
        return true;
    }

    void
    refreshActiveSession(const std::optional<std::uint32_t> preferred = std::nullopt) noexcept {
        PWTS_SESSION_INFOW entries = nullptr;
        DWORD count = 0;
        std::vector<remote::host::WindowsHostSessionCandidate> candidates;
        if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &entries, &count)) {
            candidates.reserve(count);
            for (DWORD index = 0; index < count; ++index) {
                const auto &entry = entries[index];
                USHORT *protocol = nullptr;
                DWORD protocolBytes = 0;
                const bool hasProtocol =
                    WTSQuerySessionInformationW(
                        WTS_CURRENT_SERVER_HANDLE, entry.SessionId, WTSClientProtocolType,
                        reinterpret_cast<LPWSTR *>(&protocol), &protocolBytes) != FALSE;
                const bool remote =
                    hasProtocol && protocolBytes >= sizeof(USHORT) && *protocol != 0;
                if (protocol)
                    WTSFreeMemory(protocol);
                candidates.push_back({entry.SessionId, entry.State == WTSActive, remote});
            }
            WTSFreeMemory(entries);
        }
        const auto selected =
            remote::host::WindowsHostSessionSelector::select(candidates, preferred);
        apply(remote::host::WindowsHostWtsEvent::ActiveSessionChanged, selected.value_or(0));
        if (selected && sessionLocked(*selected))
            apply(remote::host::WindowsHostWtsEvent::SessionLocked, *selected);
    }

    void onSessionChange(const DWORD eventType, const DWORD sessionId) noexcept {
        switch (eventType) {
        case WTS_SESSION_LOCK:
            // Starting an RDP session normally locks the physical console.
            // A lock notification must not make that inactive console win
            // over the active RDP session we just selected.
            refreshActiveSession();
            apply(remote::host::WindowsHostWtsEvent::SessionLocked, sessionId);
            break;
        case WTS_SESSION_UNLOCK:
            apply(remote::host::WindowsHostWtsEvent::SessionUnlocked, sessionId);
            refreshActiveSession();
            break;
        case WTS_SESSION_LOGOFF:
            apply(remote::host::WindowsHostWtsEvent::SessionLogoff, sessionId);
            refreshActiveSession();
            break;
        case WTS_CONSOLE_DISCONNECT:
        case WTS_REMOTE_DISCONNECT:
            apply(remote::host::WindowsHostWtsEvent::SessionDisconnected, sessionId);
            refreshActiveSession();
            break;
        case WTS_CONSOLE_CONNECT:
        case WTS_REMOTE_CONNECT:
        case WTS_SESSION_LOGON:
            refreshActiveSession(sessionId);
            break;
        default:
            break;
        }
    }

    void requestStop() noexcept {
        if (m_stopEvent)
            SetEvent(m_stopEvent);
        // Closing the pipe is the normal Session Host shutdown signal.  The
        // final wait/fallback happens in ServiceMain, not a SCM callback.
        m_pipe.close();
        m_securePipe.close();
    }

    void reconcile() noexcept {
        const auto snapshot = m_state.snapshot();
        if (!snapshot.activeSessionId ||
            snapshot.state == remote::host::WindowsHostSessionState::NoSession ||
            snapshot.state == remote::host::WindowsHostSessionState::Disconnected)
            return;

        if (!hostAlive(m_sessionHost, remote::host::WindowsHostDesktopKind::Default)) {
            m_pipe.close();
            launchSessionHost(*snapshot.activeSessionId,
                              remote::host::WindowsHostDesktopKind::Default, m_pipe, m_sessionHost);
        }
        if (snapshot.state == remote::host::WindowsHostSessionState::Locked &&
            !hostAlive(m_secureHost, remote::host::WindowsHostDesktopKind::Winlogon)) {
            m_securePipe.close();
            launchSessionHost(*snapshot.activeSessionId,
                              remote::host::WindowsHostDesktopKind::Winlogon, m_securePipe,
                              m_secureHost);
        }
    }

    void shutdown() noexcept {
        shutdownHost(m_securePipe, m_secureHost);
        shutdownHost(m_pipe, m_sessionHost);
        m_virtualDisplay.stop();
    }

  private:
    static bool hostAlive(PROCESS_INFORMATION &process,
                          const remote::host::WindowsHostDesktopKind desktop) noexcept {
        if (!process.hProcess)
            return false;
        DWORD exitCode = ERROR_PROCESS_ABORTED;
        if (GetExitCodeProcess(process.hProcess, &exitCode) && exitCode == STILL_ACTIVE)
            return true;
        serviceLog(std::wstring(L"Host exited on ") + desktopName(desktop), exitCode);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
        process = {};
        return false;
    }

    static bool sessionLocked(const std::uint32_t sessionId) noexcept {
        LPWSTR buffer = nullptr;
        DWORD bytes = 0;
        if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, sessionId, WtsSessionInfoEx,
                                         &buffer, &bytes))
            return false;
        bool locked = false;
        if (bytes >= sizeof(WtsInfoExPrefix)) {
            const auto *info = reinterpret_cast<const WtsInfoExPrefix *>(buffer);
            locked = info->level == 1 && info->level1.sessionFlags == WtsSessionStateLocked;
        }
        WTSFreeMemory(buffer);
        return locked;
    }

    void apply(const remote::host::WindowsHostWtsEvent event,
               const std::uint32_t sessionId) noexcept {
        const auto transition = m_state.apply(event, sessionId);
        switch (transition.secureHostAction) {
        case remote::host::WindowsHostSessionHostAction::None:
            break;
        case remote::host::WindowsHostSessionHostAction::Stop:
            shutdownHost(m_securePipe, m_secureHost);
            break;
        case remote::host::WindowsHostSessionHostAction::Start:
        case remote::host::WindowsHostSessionHostAction::Rebuild:
            shutdownHost(m_securePipe, m_secureHost);
            if (transition.activeSessionId)
                launchSessionHost(*transition.activeSessionId,
                                  remote::host::WindowsHostDesktopKind::Winlogon, m_securePipe,
                                  m_secureHost);
            break;
        }
        switch (transition.sessionHostAction) {
        case remote::host::WindowsHostSessionHostAction::None:
            break;
        case remote::host::WindowsHostSessionHostAction::Stop:
            shutdownHost(m_pipe, m_sessionHost);
            break;
        case remote::host::WindowsHostSessionHostAction::Start:
        case remote::host::WindowsHostSessionHostAction::Rebuild:
            shutdownHost(m_pipe, m_sessionHost);
            if (transition.activeSessionId)
                launchSessionHost(*transition.activeSessionId,
                                  remote::host::WindowsHostDesktopKind::Default, m_pipe,
                                  m_sessionHost);
            break;
        }
    }

    static void shutdownHost(remote::host::WindowsHostPipeServer &pipe,
                             PROCESS_INFORMATION &process) noexcept {
        pipe.close();
        if (!process.hProcess)
            return;
        if (WaitForSingleObject(process.hProcess, 3000) == WAIT_TIMEOUT)
            TerminateProcess(process.hProcess, ERROR_PROCESS_ABORTED);
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
        process = {};
    }

    static bool randomNonce(std::array<std::uint8_t, 32> *nonce) noexcept {
        if (!nonce)
            return false;
        return BCryptGenRandom(nullptr, nonce->data(), static_cast<ULONG>(nonce->size()),
                               BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
    }

    static std::wstring nonceHex(const std::array<std::uint8_t, 32> &nonce) {
        constexpr wchar_t Hex[] = L"0123456789abcdef";
        std::wstring text;
        text.reserve(nonce.size() * 2);
        for (const std::uint8_t byte : nonce) {
            text.push_back(Hex[byte >> 4U]);
            text.push_back(Hex[byte & 0x0fU]);
        }
        return text;
    }

    static std::wstring sessionHostPath(const remote::host::WindowsHostDesktopKind desktop) {
        std::array<wchar_t, 32768> path{};
        const DWORD length =
            GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0 || length >= path.size())
            return {};
        std::wstring executable(path.data(), length);
        const std::wstring::size_type slash = executable.find_last_of(L"\\/");
        if (slash == std::wstring::npos)
            return {};
        executable.resize(slash + 1);
        executable += desktop == remote::host::WindowsHostDesktopKind::Winlogon
                          ? L"pladesk-session-host.exe"
                          : L"pladesk-agent-host.exe";
        return executable;
    }

    static bool createSessionToken(const std::uint32_t sessionId,
                                   const remote::host::WindowsHostDesktopKind desktop,
                                   HANDLE *outToken) noexcept {
        if (!outToken)
            return false;
        *outToken = nullptr;
        HANDLE impersonationToken = nullptr;
        if (desktop == remote::host::WindowsHostDesktopKind::Default) {
            if (!WTSQueryUserToken(sessionId, &impersonationToken))
                return false;
        } else if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY,
                                     &impersonationToken)) {
            return false;
        }
        HANDLE primaryToken = nullptr;
        const bool duplicated =
            DuplicateTokenEx(impersonationToken,
                             TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE | TOKEN_QUERY |
                                 TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID,
                             nullptr, SecurityImpersonation, TokenPrimary, &primaryToken);
        CloseHandle(impersonationToken);
        if (!duplicated)
            return false;
        DWORD targetSessionId = sessionId;
        if (desktop == remote::host::WindowsHostDesktopKind::Winlogon &&
            !SetTokenInformation(primaryToken, TokenSessionId, &targetSessionId,
                                 sizeof(targetSessionId))) {
            CloseHandle(primaryToken);
            return false;
        }
        *outToken = primaryToken;
        return true;
    }

    static std::wstring sessionUserSid(const std::uint32_t sessionId) {
        HANDLE token = nullptr;
        if (!WTSQueryUserToken(sessionId, &token))
            return {};
        remote::host::WindowsHostPeerIdentity identity;
        const bool queried =
            remote::host::WindowsHostQueryTokenIdentity(token, sessionId, &identity);
        CloseHandle(token);
        return queried ? identity.tokenSid : std::wstring{};
    }

    void launchSessionHost(const std::uint32_t sessionId,
                           const remote::host::WindowsHostDesktopKind desktop,
                           remote::host::WindowsHostPipeServer &pipe,
                           PROCESS_INFORMATION &process) noexcept {
        HANDLE primaryToken = nullptr;
        if (!createSessionToken(sessionId, desktop, &primaryToken)) {
            serviceLog(std::wstring(L"Failed to create session token for ") + desktopName(desktop),
                       GetLastError());
            return;
        }

        remote::host::WindowsHostPeerIdentity tokenIdentity;
        const bool hasIdentity =
            remote::host::WindowsHostQueryTokenIdentity(primaryToken, sessionId, &tokenIdentity);
        if (!hasIdentity) {
            serviceLog(std::wstring(L"Failed to query session identity for ") +
                           desktopName(desktop),
                       GetLastError());
            CloseHandle(primaryToken);
            return;
        }

        remote::host::WindowsHostExpectedPeer expected;
        expected.sessionId = sessionId;
        expected.creatorProcessId = GetCurrentProcessId();
        expected.tokenSid = tokenIdentity.tokenSid;
        expected.elevated = tokenIdentity.elevated;
        const auto pipeKind = desktop == remote::host::WindowsHostDesktopKind::Winlogon
                                  ? remote::host::WindowsHostPipeKind::SecureDesktop
                                  : remote::host::WindowsHostPipeKind::Session;
        if (!randomNonce(&expected.nonce)) {
            serviceLog(std::wstring(L"Failed to create IPC nonce for ") + desktopName(desktop));
            CloseHandle(primaryToken);
            return;
        }
        const auto pipeOpen = pipe.open(expected, pipeKind);
        if (pipeOpen != remote::host::WindowsHostIpcError::None) {
            serviceLog(std::wstring(L"Failed to open host IPC pipe for ") + desktopName(desktop),
                       static_cast<DWORD>(pipeOpen));
            CloseHandle(primaryToken);
            return;
        }

        const std::wstring executable = sessionHostPath(desktop);
        if (executable.empty()) {
            serviceLog(std::wstring(L"Failed to resolve host executable for ") +
                       desktopName(desktop));
            pipe.close();
            CloseHandle(primaryToken);
            return;
        }
        const std::wstring clientSid = desktop == remote::host::WindowsHostDesktopKind::Winlogon
                                           ? sessionUserSid(sessionId)
                                           : std::wstring{};
        if (desktop == remote::host::WindowsHostDesktopKind::Winlogon && clientSid.empty()) {
            serviceLog(L"Failed to resolve the locked session user SID");
            pipe.close();
            CloseHandle(primaryToken);
            return;
        }
        const std::wstring commandLine =
            L"\"" + executable + L"\" --service-pid " + std::to_wstring(expected.creatorProcessId) +
            L" --session-id " + std::to_wstring(sessionId) + L" --nonce " +
            nonceHex(expected.nonce) + L" --desktop " +
            (desktop == remote::host::WindowsHostDesktopKind::Winlogon ? L"winlogon" : L"default") +
            L" --bridge-nonce " + nonceHex(m_bridgeNonce) +
            (desktop == remote::host::WindowsHostDesktopKind::Winlogon
                 ? L" --client-sid " + clientSid
                 : std::wstring{});
        std::vector<wchar_t> mutableCommand(commandLine.cbegin(), commandLine.cend());
        mutableCommand.push_back(L'\0');
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.lpDesktop = const_cast<LPWSTR>(
            desktop == remote::host::WindowsHostDesktopKind::Winlogon ? L"winsta0\\Winlogon"
                                                                      : L"winsta0\\default");
        PROCESS_INFORMATION child{};
        LPVOID environment = nullptr;
        if (!CreateEnvironmentBlock(&environment, primaryToken, FALSE)) {
            const DWORD error = GetLastError();
            serviceLog(std::wstring(L"Failed to create host environment for ") +
                           desktopName(desktop),
                       error);
            pipe.close();
            CloseHandle(primaryToken);
            return;
        }
        const std::wstring::size_type executableSlash = executable.find_last_of(L"\\/");
        const std::wstring workingDirectory = executableSlash == std::wstring::npos
                                                  ? std::wstring{}
                                                  : executable.substr(0, executableSlash);
        const BOOL created = CreateProcessAsUserW(
            primaryToken, executable.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
            CREATE_UNICODE_ENVIRONMENT, environment,
            workingDirectory.empty() ? nullptr : workingDirectory.c_str(), &startup, &child);
        const DWORD createError = created ? ERROR_SUCCESS : GetLastError();
        DestroyEnvironmentBlock(environment);
        CloseHandle(primaryToken);
        if (!created) {
            serviceLog(std::wstring(L"Failed to launch host process for ") + desktopName(desktop),
                       createError);
            pipe.close();
            return;
        }
        process = child;
        pipe.expectProcess(child.hProcess, child.dwProcessId);

        // The pipe is created before the process, and no client is trusted
        // until this bounded hello and OS-observed identity both validate.
        const auto authenticated = pipe.acceptAndAuthenticate();
        if (authenticated != remote::host::WindowsHostIpcError::None) {
            serviceLog(std::wstring(L"Host IPC authentication failed for ") + desktopName(desktop) +
                           L": " + ipcErrorName(authenticated),
                       static_cast<DWORD>(authenticated));
            shutdownHost(pipe, process);
            return;
        }
        serviceLog(std::wstring(L"Host ready on ") + desktopName(desktop) + L" desktop");
    }

    HANDLE m_stopEvent = nullptr;
    remote::host::WindowsHostStateMachine m_state;
    remote::host::WindowsHostPipeServer m_pipe;
    remote::host::WindowsHostPipeServer m_securePipe;
    PROCESS_INFORMATION m_sessionHost{};
    PROCESS_INFORMATION m_secureHost{};
    std::array<std::uint8_t, 32> m_bridgeNonce{};
    remote::host::WindowsVirtualDisplayDeviceHost m_virtualDisplay;
};

SERVICE_STATUS_HANDLE g_statusHandle = nullptr;
HANDLE g_stopEvent = nullptr;
ServiceRuntime g_runtime;

void reportStatus(const DWORD state, const DWORD win32ExitCode = NO_ERROR) noexcept {
    if (!g_statusHandle)
        return;
    SERVICE_STATUS status{};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = state;
    status.dwWin32ExitCode = win32ExitCode;
    status.dwControlsAccepted =
        state == SERVICE_RUNNING
            ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE
            : 0;
    SetServiceStatus(g_statusHandle, &status);
}

DWORD WINAPI handlerEx(const DWORD control, const DWORD eventType, LPVOID eventData, LPVOID) {
    switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        reportStatus(SERVICE_STOP_PENDING);
        g_runtime.requestStop();
        return NO_ERROR;
    case SERVICE_CONTROL_SESSIONCHANGE:
        if (eventData)
            g_runtime.onSessionChange(
                eventType, static_cast<WTSSESSION_NOTIFICATION *>(eventData)->dwSessionId);
        return NO_ERROR;
    default:
        return NO_ERROR;
    }
}

void WINAPI serviceMain(DWORD, LPWSTR *) {
    g_statusHandle = RegisterServiceCtrlHandlerExW(ServiceName, handlerEx, nullptr);
    if (!g_statusHandle)
        return;
    reportStatus(SERVICE_START_PENDING);
    serviceLog(L"PlaDesk Host service starting");
    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stopEvent) {
        reportStatus(SERVICE_STOPPED, GetLastError());
        return;
    }
    if (!g_runtime.initialise(g_stopEvent)) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
        reportStatus(SERVICE_STOPPED, ERROR_GEN_FAILURE);
        return;
    }
    g_runtime.refreshActiveSession();
    reportStatus(SERVICE_RUNNING);
    serviceLog(L"PlaDesk Host service running");
    while (WaitForSingleObject(g_stopEvent, ReconcileIntervalMs) == WAIT_TIMEOUT)
        g_runtime.reconcile();
    g_runtime.shutdown();
    CloseHandle(g_stopEvent);
    g_stopEvent = nullptr;
    serviceLog(L"PlaDesk Host service stopped");
    reportStatus(SERVICE_STOPPED);
}

int runDryRun(const int argc, wchar_t *argv[]) {
    if (argc != 2 || std::wcscmp(argv[1], L"--dry-run") != 0)
        return ERROR_CALL_NOT_IMPLEMENTED;
    remote::host::WindowsHostStateMachine stateMachine;
    const auto initial = stateMachine.snapshot();
    return initial.serviceOnline && !initial.sessionHostInteractive ? ERROR_SUCCESS
                                                                    : ERROR_GEN_FAILURE;
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return ERROR_INVALID_PARAMETER;
    if (argc == 2 && std::wcscmp(argv[1], L"--dry-run") == 0) {
        const int result = runDryRun(argc, argv);
        LocalFree(argv);
        return result;
    }
    LocalFree(argv);

    SERVICE_TABLE_ENTRYW dispatchTable[] = {{const_cast<LPWSTR>(ServiceName), serviceMain},
                                            {nullptr, nullptr}};
    if (!StartServiceCtrlDispatcherW(dispatchTable))
        return static_cast<int>(GetLastError());
    return ERROR_SUCCESS;
}
