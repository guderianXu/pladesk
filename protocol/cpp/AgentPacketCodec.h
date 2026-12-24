#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string_view>
#include <vector>

namespace remote::agent {

enum class AgentPeerRole : std::uint8_t { Controller, Controlled };
enum class AgentChannel : std::uint8_t {
    Control = 1,
    Video = 2,
    Gamepad = 3,
    Clipboard = 4,
    File = 5,
    Audio = 6,
};

enum class PacketError : std::uint8_t {
    None,
    InvalidFormat,
    UnsupportedVersion,
    InvalidChannel,
    PayloadTooLarge,
    AuthenticationFailed,
    Replay
};

struct DecodedPacket {
    PacketError error = PacketError::InvalidFormat;
    AgentChannel channel = AgentChannel::Control;
    std::uint64_t sequence = 0;
    std::vector<unsigned char> payload;

    [[nodiscard]] explicit operator bool() const noexcept { return error == PacketError::None; }
};

// Authenticates every application message in addition to the DTLS transport.
// This binds a libdatachannel connection to the identities verified by the
// Agent handshake. One codec instance belongs to exactly one session.
class AgentPacketCodec {
  public:
    static constexpr std::size_t MaximumPayloadSize = 1024 * 1024;
    // A maximum Agent video frame uses fewer than 512 authenticated packets;
    // keep twice that distance available for unordered delivery and jitter.
    static constexpr std::size_t ReplayWindowBits = 1024;
    static_assert(ReplayWindowBits % 64 == 0);

    AgentPacketCodec(std::span<const unsigned char> mediaKey, AgentPeerRole localRole);
    ~AgentPacketCodec();

    AgentPacketCodec(const AgentPacketCodec &) = delete;
    AgentPacketCodec &operator=(const AgentPacketCodec &) = delete;

    [[nodiscard]] std::vector<unsigned char>
    seal(AgentChannel channel, std::span<const unsigned char> payload);
    [[nodiscard]] DecodedPacket open(std::span<const unsigned char> packet);

  private:
    struct DirectionSecret {
        std::vector<unsigned char> key;
        std::array<unsigned char, 4> nonceSalt{};
    };
    struct ReplayState {
        std::uint64_t highest = 0;
        std::array<std::uint64_t, ReplayWindowBits / 64> window{};
    };

    [[nodiscard]] static std::size_t channelIndex(AgentChannel channel);
    [[nodiscard]] static DirectionSecret
    directionSecret(std::span<const unsigned char> mediaKey, std::string_view label);
    [[nodiscard]] static std::array<unsigned char, 12>
    nonce(const DirectionSecret &secret, std::uint64_t sequence) noexcept;
    static void shiftReplayWindow(ReplayState &state, std::uint64_t distance) noexcept;
    [[nodiscard]] bool acceptSequence(std::size_t index, std::uint64_t sequence) noexcept;

    DirectionSecret m_send;
    DirectionSecret m_receive;
    std::array<std::uint64_t, 6> m_sendSequence{};
    std::array<ReplayState, 6> m_receiveReplay{};
    std::mutex m_mutex;
};

} // namespace remote::agent
