#pragma once

#include "core/ClipboardPayload.h"

#include <QByteArray>

#include <cstdint>
#include <optional>
#include <vector>

namespace remote::agent {

enum class AgentClipboardReceiveResult : std::uint8_t {
    Incomplete,
    Complete,
    Invalid,
    TooLarge
};

// Clipboard data is carried by a dedicated reliable, ordered Agent channel.
// Every application fragment is authenticated again by AgentPacketCodec; the
// repeated lengths below make each fragment independently bounds-checkable.
class AgentClipboardProtocol final {
  public:
    static constexpr qsizetype MaximumTextBytes = 4 * 1024 * 1024;
    static constexpr qsizetype MaximumHtmlBytes = 4 * 1024 * 1024;
    static constexpr qsizetype MaximumPngBytes = 32 * 1024 * 1024;
    static constexpr qsizetype MaximumTransferBytes =
        MaximumTextBytes + MaximumHtmlBytes + MaximumPngBytes;
    static constexpr qsizetype MaximumChunkBytes = 256 * 1024;

    [[nodiscard]] static std::optional<std::vector<QByteArray>>
    encode(const ClipboardPayload &payload, std::uint64_t transferId);
};

class AgentClipboardReceiver final {
  public:
    [[nodiscard]] AgentClipboardReceiveResult accept(const QByteArray &fragment,
                                                      ClipboardPayload *completed);
    void reset() noexcept;

  private:
    std::uint64_t m_transferId = 0;
    std::uint8_t m_flags = 0;
    std::uint32_t m_textBytes = 0;
    std::uint32_t m_htmlBytes = 0;
    std::uint32_t m_pngBytes = 0;
    qsizetype m_received = 0;
    QByteArray m_payload;
};

} // namespace remote::agent
