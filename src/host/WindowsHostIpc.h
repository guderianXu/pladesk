#pragma once

#include "host/WindowsHostProtocol.h"

#include <array>
#include <cstdint>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace remote::host {

// Identity observed by the service after a local named-pipe client connects.
// The PID and session come from the pipe APIs; SID/elevation come from the
// impersonated pipe token.  None of these values are accepted from the wire.
struct WindowsHostPeerIdentity {
    std::uint32_t processId = 0;
    std::uint32_t sessionId = 0;
    // FILETIME represented as an unsigned 64-bit integer.  This binds a PID
    // to one process lifetime so a recycled PID cannot satisfy the launch
    // expectation.
    std::uint64_t processCreationTime = 0;
    bool processIdentityAvailable = false;
    std::wstring tokenSid;
    bool elevated = false;
};

struct WindowsHostExpectedPeer {
    // The PID comes from PROCESS_INFORMATION after the service creates the
    // Session Host. expectProcess binds the retained CreateProcess handle to
    // its OS-observed creation time before the server accepts a pipe client.
    std::uint32_t processId = 0;
    std::uint32_t sessionId = 0;
    std::uint32_t creatorProcessId = 0;
    std::uint64_t processCreationTime = 0;
    std::wstring tokenSid;
    bool elevated = false;
    std::array<std::uint8_t, 32> nonce{};
};

enum class WindowsHostIpcError {
    None,
    InvalidExpectedIdentity,
    InvalidPacket,
    WrongRole,
    ProcessIdMismatch,
    SessionIdMismatch,
    CreatorMismatch,
    NonceMismatch,
    TokenSidMismatch,
    ElevationMismatch,
    PipeCreateFailed,
    PipeConnectFailed,
    PeerIdentityUnavailable,
    ImpersonationFailed,
    PeerTokenUnavailable,
    ReadFailed,
    WriteFailed,
};

enum class WindowsHostPipeKind { Session, SecureDesktop };

// This policy is platform-neutral so its fail-closed identity checks are
// unit-testable on Linux.  The Windows implementation supplies the peer data
// exclusively from the named-pipe connection, OS process metadata, and the
// impersonated token.
class WindowsHostIpcPolicy final {
  public:
    static constexpr wchar_t PipeName[] = L"\\\\.\\pipe\\RemoteHost.SessionHost.v1";
    static constexpr wchar_t SecurePipeName[] = L"\\\\.\\pipe\\RemoteHost.WinlogonHost.v1";

    [[nodiscard]] static WindowsHostIpcError
    validate(const WindowsHostDecodedMessage &message, const WindowsHostPeerIdentity &peer,
             const WindowsHostExpectedPeer &expected) noexcept;
};

#ifdef _WIN32

[[nodiscard]] bool WindowsHostQueryTokenIdentity(HANDLE token, std::uint32_t sessionId,
                                                 WindowsHostPeerIdentity *identity) noexcept;

// A one-client local-only pipe.  The DACL grants SYSTEM and exactly the
// selected WTS user's SID; PIPE_REJECT_REMOTE_CLIENTS rejects SMB clients.
class WindowsHostPipeServer final {
  public:
    WindowsHostPipeServer() = default;
    ~WindowsHostPipeServer();
    WindowsHostPipeServer(const WindowsHostPipeServer &) = delete;
    WindowsHostPipeServer &operator=(const WindowsHostPipeServer &) = delete;

    [[nodiscard]] WindowsHostIpcError
    open(const WindowsHostExpectedPeer &expected,
         WindowsHostPipeKind kind = WindowsHostPipeKind::Session) noexcept;
    void expectProcess(HANDLE process, std::uint32_t processId) noexcept;
    [[nodiscard]] WindowsHostIpcError acceptAndAuthenticate() noexcept;
    void close() noexcept;

  private:
    HANDLE m_pipe = INVALID_HANDLE_VALUE;
    WindowsHostExpectedPeer m_expected;
    std::wstring m_pipeName;
};

class WindowsHostClientConnection final {
  public:
    WindowsHostClientConnection() = default;
    ~WindowsHostClientConnection();
    WindowsHostClientConnection(const WindowsHostClientConnection &) = delete;
    WindowsHostClientConnection &operator=(const WindowsHostClientConnection &) = delete;

    [[nodiscard]] WindowsHostIpcError
    connectAndAuthenticate(const WindowsHostHello &hello,
                           WindowsHostPipeKind kind = WindowsHostPipeKind::Session) noexcept;
    void waitForShutdown() noexcept;
    void close() noexcept;
    [[nodiscard]] bool connected() const noexcept {
        return m_pipe != INVALID_HANDLE_VALUE;
    }

  private:
    HANDLE m_pipe = INVALID_HANDLE_VALUE;
};

// Compatibility helper for the small secure host: authenticate, block until
// the service closes its end, then return.
[[nodiscard]] WindowsHostIpcError
WindowsHostConnectAndAuthenticate(const WindowsHostHello &hello,
                                  WindowsHostPipeKind kind = WindowsHostPipeKind::Session) noexcept;

#endif

} // namespace remote::host
