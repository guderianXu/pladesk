#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace remote::host {

enum class WindowsHostRole : std::uint8_t { Service = 1, SessionHost = 2 };
enum class WindowsHostMessageType : std::uint16_t { Hello = 1 };

struct WindowsHostHello {
    WindowsHostRole role = WindowsHostRole::Service;
    std::uint32_t processId = 0;
    std::uint32_t sessionId = 0;
    // The service PID is an explicit launch binding.  It is not an identity
    // proof by itself; the pipe server also verifies the client token.
    std::uint32_t creatorProcessId = 0;
    std::array<std::uint8_t, 32> nonce{};
};

enum class WindowsHostProtocolError {
    None,
    TooShort,
    InvalidMagic,
    UnsupportedVersion,
    PayloadTooLarge,
    LengthMismatch,
    UnknownMessageType,
    InvalidHello,
};

struct WindowsHostDecodedMessage {
    WindowsHostProtocolError error = WindowsHostProtocolError::TooShort;
    std::optional<WindowsHostHello> hello;

    [[nodiscard]] bool valid() const noexcept { return error == WindowsHostProtocolError::None; }
};

// This is an in-process serialization boundary only. It neither opens a named
// pipe nor grants an identity: its caller must still apply pipe ACL and peer
// process/session identity checks before accepting a decoded hello.
class WindowsHostProtocol final {
  public:
    static constexpr std::uint32_t Magic = 0x54534852U; // "RHST" in little endian bytes
    static constexpr std::uint16_t Version = 1;
    static constexpr std::size_t HeaderSize = 12;
    static constexpr std::size_t MaximumPayloadBytes = 4096;
    static constexpr std::size_t HelloPayloadSize = 45;

    [[nodiscard]] static bool isValidHello(const WindowsHostHello &hello) noexcept;
    [[nodiscard]] static std::vector<std::uint8_t> encodeHello(const WindowsHostHello &hello);
    [[nodiscard]] static WindowsHostDecodedMessage decode(
        std::span<const std::uint8_t> packet) noexcept;
};

} // namespace remote::host
