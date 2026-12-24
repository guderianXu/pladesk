#include "host/WindowsHostIpc.h"

#include <algorithm>

#ifdef _WIN32
#include <sddl.h>
#endif

namespace remote::host {
namespace {

bool hasNonce(const std::array<std::uint8_t, 32> &nonce) noexcept {
    return std::any_of(nonce.cbegin(), nonce.cend(),
                       [](const std::uint8_t byte) { return byte != 0; });
}

bool sameNonce(const std::array<std::uint8_t, 32> &left,
               const std::array<std::uint8_t, 32> &right) noexcept {
    std::uint8_t difference = 0;
    for (std::size_t index = 0; index < left.size(); ++index)
        difference |= static_cast<std::uint8_t>(left[index] ^ right[index]);
    return difference == 0;
}

} // namespace

WindowsHostIpcError
WindowsHostIpcPolicy::validate(const WindowsHostDecodedMessage &message,
                               const WindowsHostPeerIdentity &peer,
                               const WindowsHostExpectedPeer &expected) noexcept {
    if (expected.processId == 0 || expected.sessionId == 0 || expected.creatorProcessId == 0 ||
        expected.processCreationTime == 0 || expected.tokenSid.empty() || !hasNonce(expected.nonce))
        return WindowsHostIpcError::InvalidExpectedIdentity;
    if (!message.valid() || !message.hello)
        return WindowsHostIpcError::InvalidPacket;

    const WindowsHostHello &hello = *message.hello;
    if (hello.role != WindowsHostRole::SessionHost)
        return WindowsHostIpcError::WrongRole;
    // A pipe PID is not a stable identity by itself.  Refuse the peer if its
    // process record could not be queried or belongs to a different process
    // lifetime than the one launched by the service.
    if (!peer.processIdentityAvailable || peer.processId != expected.processId ||
        hello.processId != expected.processId ||
        peer.processCreationTime != expected.processCreationTime)
        return WindowsHostIpcError::PeerIdentityUnavailable;
    if (peer.sessionId != expected.sessionId || hello.sessionId != expected.sessionId)
        return WindowsHostIpcError::SessionIdMismatch;
    // The exact PID and creation time above are taken from the process handle
    // returned directly by CreateProcessAsUser. They bind the pipe client to
    // the service-created process without relying on a racy Toolhelp parent
    // snapshot. The hello still binds the launch to this service PID and nonce.
    if (hello.creatorProcessId != expected.creatorProcessId)
        return WindowsHostIpcError::CreatorMismatch;
    if (!sameNonce(hello.nonce, expected.nonce))
        return WindowsHostIpcError::NonceMismatch;
    if (peer.tokenSid.empty() || peer.tokenSid != expected.tokenSid)
        return WindowsHostIpcError::TokenSidMismatch;
    if (peer.elevated != expected.elevated)
        return WindowsHostIpcError::ElevationMismatch;
    return WindowsHostIpcError::None;
}

#ifdef _WIN32
namespace {

bool readExact(const HANDLE pipe, std::uint8_t *buffer, const std::size_t bytes) noexcept {
    std::size_t offset = 0;
    while (offset < bytes) {
        DWORD read = 0;
        const DWORD requested = static_cast<DWORD>(bytes - offset);
        if (!ReadFile(pipe, buffer + offset, requested, &read, nullptr) || read == 0)
            return false;
        offset += read;
    }
    return true;
}

bool writeExact(const HANDLE pipe, const std::uint8_t *buffer, const std::size_t bytes) noexcept {
    std::size_t offset = 0;
    while (offset < bytes) {
        DWORD written = 0;
        const DWORD requested = static_cast<DWORD>(bytes - offset);
        if (!WriteFile(pipe, buffer + offset, requested, &written, nullptr) || written == 0)
            return false;
        offset += written;
    }
    return true;
}

std::uint32_t readLittleEndianU32(const std::uint8_t *data) noexcept {
    return static_cast<std::uint32_t>(data[0]) | (static_cast<std::uint32_t>(data[1]) << 8U) |
           (static_cast<std::uint32_t>(data[2]) << 16U) |
           (static_cast<std::uint32_t>(data[3]) << 24U);
}

std::uint64_t fileTimeValue(const FILETIME &fileTime) noexcept {
    return (static_cast<std::uint64_t>(fileTime.dwHighDateTime) << 32U) |
           static_cast<std::uint64_t>(fileTime.dwLowDateTime);
}

bool queryProcessCreationTime(const HANDLE process, std::uint64_t *processCreationTime) noexcept {
    if (!process || !processCreationTime)
        return false;
    FILETIME creation{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    const bool hasCreationTime =
        GetProcessTimes(process, &creation, &exit, &kernel, &user) != FALSE;
    *processCreationTime = fileTimeValue(creation);
    return hasCreationTime && *processCreationTime != 0;
}

bool queryProcessCreationTime(const DWORD processId, std::uint64_t *processCreationTime) noexcept {
    if (processId == 0)
        return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!process)
        return false;
    const bool queried = queryProcessCreationTime(process, processCreationTime);
    CloseHandle(process);
    return queried;
}

} // namespace

bool WindowsHostQueryTokenIdentity(const HANDLE token, const std::uint32_t sessionId,
                                   WindowsHostPeerIdentity *identity) noexcept {
    if (!token || !identity)
        return false;
    DWORD bytes = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes == 0)
        return false;
    std::vector<std::uint8_t> userBuffer(bytes);
    if (!GetTokenInformation(token, TokenUser, userBuffer.data(), bytes, &bytes))
        return false;
    auto *user = reinterpret_cast<TOKEN_USER *>(userBuffer.data());
    LPWSTR sidText = nullptr;
    if (!ConvertSidToStringSidW(user->User.Sid, &sidText))
        return false;
    identity->tokenSid.assign(sidText);
    LocalFree(sidText);

    TOKEN_ELEVATION elevation{};
    if (!GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &bytes))
        return false;
    identity->sessionId = sessionId;
    identity->elevated = elevation.TokenIsElevated != 0;
    return true;
}

WindowsHostPipeServer::~WindowsHostPipeServer() {
    close();
}

WindowsHostIpcError WindowsHostPipeServer::open(const WindowsHostExpectedPeer &expected,
                                                const WindowsHostPipeKind kind) noexcept {
    close();
    // The process ID is assigned after this pipe is created and the Session
    // Host is launched.  It must be supplied before acceptAndAuthenticate().
    if (expected.sessionId == 0 || expected.creatorProcessId == 0 || expected.tokenSid.empty() ||
        !hasNonce(expected.nonce))
        return WindowsHostIpcError::InvalidExpectedIdentity;

    const std::wstring sddl = L"D:P(A;;GA;;;SY)(A;;GRGW;;;" + expected.tokenSid + L")";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                              &descriptor, nullptr))
        return WindowsHostIpcError::PipeCreateFailed;
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.lpSecurityDescriptor = descriptor;

    m_pipeName = kind == WindowsHostPipeKind::SecureDesktop ? WindowsHostIpcPolicy::SecurePipeName
                                                            : WindowsHostIpcPolicy::PipeName;
    m_pipe = CreateNamedPipeW(
        m_pipeName.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096,
        4096, 0, &attributes);
    LocalFree(descriptor);
    if (m_pipe == INVALID_HANDLE_VALUE)
        return WindowsHostIpcError::PipeCreateFailed;
    m_expected = expected;
    return WindowsHostIpcError::None;
}

void WindowsHostPipeServer::expectProcess(const HANDLE process,
                                          const std::uint32_t processId) noexcept {
    m_expected.processId = processId;
    m_expected.processCreationTime = 0;
    static_cast<void>(queryProcessCreationTime(process, &m_expected.processCreationTime));
}

WindowsHostIpcError WindowsHostPipeServer::acceptAndAuthenticate() noexcept {
    if (m_pipe == INVALID_HANDLE_VALUE)
        return WindowsHostIpcError::PipeConnectFailed;
    // expectProcess must have bound the just-created Session Host's PID to
    // its OS creation time before any client can be accepted.
    if (m_expected.processId == 0 || m_expected.processCreationTime == 0)
        return WindowsHostIpcError::PeerIdentityUnavailable;
    const ULONGLONG deadline = GetTickCount64() + 5000;
    bool connected = false;
    while (!connected && GetTickCount64() < deadline) {
        if (ConnectNamedPipe(m_pipe, nullptr)) {
            connected = true;
            break;
        }
        const DWORD error = GetLastError();
        if (error == ERROR_PIPE_CONNECTED) {
            connected = true;
            break;
        }
        if (error != ERROR_PIPE_LISTENING && error != ERROR_NO_DATA &&
            error != ERROR_PIPE_NOT_CONNECTED)
            return WindowsHostIpcError::PipeConnectFailed;
        Sleep(10);
    }
    if (!connected)
        return WindowsHostIpcError::PipeConnectFailed;
    DWORD waitMode = PIPE_READMODE_BYTE | PIPE_WAIT;
    if (!SetNamedPipeHandleState(m_pipe, &waitMode, nullptr, nullptr))
        return WindowsHostIpcError::PipeConnectFailed;

    WindowsHostPeerIdentity peer;
    DWORD clientProcessId = 0;
    DWORD clientSessionId = 0;
    if (!GetNamedPipeClientProcessId(m_pipe, &clientProcessId) ||
        !GetNamedPipeClientSessionId(m_pipe, &clientSessionId))
        return WindowsHostIpcError::PeerIdentityUnavailable;
    peer.processId = clientProcessId;
    peer.processIdentityAvailable =
        queryProcessCreationTime(clientProcessId, &peer.processCreationTime);
    if (!peer.processIdentityAvailable)
        return WindowsHostIpcError::PeerIdentityUnavailable;

    std::array<std::uint8_t, WindowsHostProtocol::HeaderSize> header{};
    if (!readExact(m_pipe, header.data(), header.size()))
        return WindowsHostIpcError::ReadFailed;
    const std::size_t payloadLength = readLittleEndianU32(header.data() + 8);
    if (payloadLength > WindowsHostProtocol::MaximumPayloadBytes)
        return WindowsHostIpcError::InvalidPacket;
    std::vector<std::uint8_t> packet(header.begin(), header.end());
    packet.resize(packet.size() + payloadLength);
    if (!readExact(m_pipe, packet.data() + header.size(), payloadLength))
        return WindowsHostIpcError::ReadFailed;

    // ImpersonateNamedPipeClient uses the security context of the last message
    // read from the pipe. Calling it before the first ReadFile leaves no client
    // message context and fails on real Windows hosts. The packet above is
    // strictly bounded and remains untrusted until the OS-token and protocol
    // policy checks below both succeed.
    if (!ImpersonateNamedPipeClient(m_pipe))
        return WindowsHostIpcError::ImpersonationFailed;
    HANDLE clientToken = nullptr;
    const bool opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &clientToken);
    const bool identified =
        opened && WindowsHostQueryTokenIdentity(clientToken, clientSessionId, &peer);
    if (clientToken)
        CloseHandle(clientToken);
    RevertToSelf();
    if (!identified)
        return WindowsHostIpcError::PeerTokenUnavailable;

    const WindowsHostIpcError validation =
        WindowsHostIpcPolicy::validate(WindowsHostProtocol::decode(packet), peer, m_expected);
    if (validation != WindowsHostIpcError::None)
        return validation;
    const std::uint8_t accepted = 1;
    return writeExact(m_pipe, &accepted, 1) ? WindowsHostIpcError::None
                                            : WindowsHostIpcError::WriteFailed;
}

void WindowsHostPipeServer::close() noexcept {
    if (m_pipe == INVALID_HANDLE_VALUE)
        return;
    DisconnectNamedPipe(m_pipe);
    CloseHandle(m_pipe);
    m_pipe = INVALID_HANDLE_VALUE;
    m_pipeName.clear();
}

WindowsHostClientConnection::~WindowsHostClientConnection() {
    close();
}

WindowsHostIpcError
WindowsHostClientConnection::connectAndAuthenticate(const WindowsHostHello &hello,
                                                    const WindowsHostPipeKind kind) noexcept {
    close();
    const std::vector<std::uint8_t> packet = WindowsHostProtocol::encodeHello(hello);
    if (packet.empty())
        return WindowsHostIpcError::InvalidPacket;
    const wchar_t *pipeName = kind == WindowsHostPipeKind::SecureDesktop
                                  ? WindowsHostIpcPolicy::SecurePipeName
                                  : WindowsHostIpcPolicy::PipeName;
    if (!WaitNamedPipeW(pipeName, 5000))
        return WindowsHostIpcError::PipeConnectFailed;
    m_pipe = CreateFileW(pipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
    if (m_pipe == INVALID_HANDLE_VALUE)
        return WindowsHostIpcError::PipeConnectFailed;
    const bool sent = writeExact(m_pipe, packet.data(), packet.size());
    std::uint8_t accepted = 0;
    const bool received = sent && readExact(m_pipe, &accepted, 1);
    if (!received || accepted != 1) {
        close();
        return received ? WindowsHostIpcError::InvalidPacket : WindowsHostIpcError::ReadFailed;
    }
    return WindowsHostIpcError::None;
}

void WindowsHostClientConnection::waitForShutdown() noexcept {
    if (m_pipe == INVALID_HANDLE_VALUE)
        return;
    std::uint8_t shutdown = 0;
    DWORD read = 0;
    ReadFile(m_pipe, &shutdown, 1, &read, nullptr);
}

void WindowsHostClientConnection::close() noexcept {
    if (m_pipe == INVALID_HANDLE_VALUE)
        return;
    CancelIoEx(m_pipe, nullptr);
    CloseHandle(m_pipe);
    m_pipe = INVALID_HANDLE_VALUE;
}

WindowsHostIpcError WindowsHostConnectAndAuthenticate(const WindowsHostHello &hello,
                                                      const WindowsHostPipeKind kind) noexcept {
    WindowsHostClientConnection connection;
    const auto result = connection.connectAndAuthenticate(hello, kind);
    if (result != WindowsHostIpcError::None)
        return result;
    connection.waitForShutdown();
    return WindowsHostIpcError::None;
}

#endif

} // namespace remote::host
