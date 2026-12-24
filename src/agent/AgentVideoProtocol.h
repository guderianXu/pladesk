#pragma once

#include "AgentPacketCodec.h"

#include <QByteArray>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace remote::agent {

enum class AgentVideoCodec : std::uint8_t {
    Jpeg = 1,
    H264 = 2, // complete Annex-B access unit
    Hevc = 3, // complete Annex-B access unit
};

struct AgentVideoFrame {
    AgentVideoCodec codec = AgentVideoCodec::Jpeg;
    std::uint64_t frameId = 0;
    std::uint64_t captureTimestampMicros = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    QByteArray encoded;
};

namespace AgentVideoProtocol {

inline constexpr std::array<std::uint8_t, 4> Magic{'A', 'V', 'F', '1'};
inline constexpr std::uint8_t Version = 1;
inline constexpr std::size_t WireHeaderSize = 52;
inline constexpr std::size_t MaximumWidth = 16'384;
inline constexpr std::size_t MaximumHeight = 16'384;
inline constexpr std::size_t MaximumPixels = 64ULL * 1024ULL * 1024ULL;
inline constexpr std::size_t MaximumEncodedFrameBytes = 16ULL * 1024ULL * 1024ULL;
inline constexpr std::size_t MaximumChunkBytes = 48ULL * 1024ULL;
inline constexpr std::uint32_t MaximumChunkCount = 512;
inline constexpr std::size_t MaximumDataChannelPayload =
    AgentPacketCodec::MaximumPayloadSize;
inline constexpr std::size_t MaximumFragmentPayloadBytes = WireHeaderSize + MaximumChunkBytes;

static_assert(MaximumFragmentPayloadBytes < MaximumDataChannelPayload,
              "video fragments must stay below the authenticated packet limit");
static_assert(MaximumChunkCount >=
                  (MaximumEncodedFrameBytes + MaximumChunkBytes - 1) / MaximumChunkBytes,
              "the chunk-count bound must carry the maximum encoded frame");

} // namespace AgentVideoProtocol

class AgentVideoFragmenter final {
  public:
    AgentVideoFragmenter() = default;

    AgentVideoFragmenter(const AgentVideoFragmenter &) = delete;
    AgentVideoFragmenter &operator=(const AgentVideoFragmenter &) = delete;

    [[nodiscard]] std::optional<std::vector<QByteArray>>
    fragment(const AgentVideoFrame &frame);
    void reset() noexcept { m_lastFrameId = 0; }
    [[nodiscard]] std::uint64_t lastFrameId() const noexcept { return m_lastFrameId; }

  private:
    std::uint64_t m_lastFrameId = 0;
};

enum class AgentVideoPushResult : std::uint8_t {
    Accepted,
    Completed,
    Duplicate,
    Stale,
    Rejected,
};

class AgentVideoReassembler final {
  public:
    AgentVideoReassembler() = default;

    AgentVideoReassembler(const AgentVideoReassembler &) = delete;
    AgentVideoReassembler &operator=(const AgentVideoReassembler &) = delete;

    [[nodiscard]] AgentVideoPushResult ingest(const QByteArray &payload,
                                              AgentVideoFrame *completedFrame = nullptr);
    void reset() noexcept;
    [[nodiscard]] bool hasPending() const noexcept { return m_pending.has_value(); }
    [[nodiscard]] std::uint64_t lastDeliveredFrameId() const noexcept {
        return m_lastDeliveredFrameId;
    }

  private:
    struct PendingFrame {
        AgentVideoCodec codec = AgentVideoCodec::Jpeg;
        std::uint64_t frameId = 0;
        std::uint64_t captureTimestampMicros = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint32_t totalEncodedBytes = 0;
        std::uint32_t chunkCount = 0;
        std::uint32_t receivedChunkCount = 0;
        std::size_t receivedBytes = 0;
        std::vector<QByteArray> chunks;
        std::vector<std::uint8_t> received;
    };

    std::optional<PendingFrame> m_pending;
    std::uint64_t m_lastDeliveredFrameId = 0;
};

} // namespace remote::agent
