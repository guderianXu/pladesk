#pragma once

#include <QByteArray>
#include <QString>
#include <QStringView>

#include <cstdint>
#include <optional>

namespace remote::agent {

enum class AgentFileMessageType : std::uint8_t {
    Offer = 1,
    Accept = 2,
    Reject = 3,
    Chunk = 4,
    Complete = 5,
    Finished = 6,
    Cancel = 7,
};

struct AgentFileMessage {
    AgentFileMessageType type = AgentFileMessageType::Cancel;
    std::uint64_t transferId = 0;
    QString fileName;
    std::uint64_t fileSize = 0;
    QByteArray sha256;
    std::uint64_t offset = 0;
    QByteArray chunk;
};

// Binary messages carried inside the authenticated Agent packet envelope.
// The protocol is deliberately single-file and path-free: only a validated
// basename crosses the network, and the receiving user chooses the target.
class AgentFileTransferProtocol final {
  public:
    static constexpr std::uint64_t MaximumFileBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
    static constexpr qsizetype MaximumChunkBytes = 64 * 1024;
    static constexpr qsizetype MaximumFileNameBytes = 255;
    static constexpr qsizetype Sha256Bytes = 32;

    [[nodiscard]] static bool validFileName(QStringView name);
    [[nodiscard]] static std::optional<QByteArray>
    offer(std::uint64_t transferId, QStringView fileName, std::uint64_t fileSize,
          const QByteArray &sha256);
    [[nodiscard]] static std::optional<QByteArray> simple(AgentFileMessageType type,
                                                         std::uint64_t transferId);
    [[nodiscard]] static std::optional<QByteArray> chunk(std::uint64_t transferId,
                                                        std::uint64_t offset,
                                                        const QByteArray &bytes);
    [[nodiscard]] static std::optional<AgentFileMessage> decode(const QByteArray &payload);
};

} // namespace remote::agent
