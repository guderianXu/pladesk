#include "agent/AgentFileTransferProtocol.h"

#include <algorithm>
#include <array>

namespace remote::agent {
namespace {

constexpr std::array<char, 4> Magic{'R', 'A', 'F', '1'};
constexpr std::uint8_t Version = 1;
constexpr qsizetype HeaderBytes = 16;
constexpr qsizetype OfferFixedBytes = HeaderBytes + 8 + AgentFileTransferProtocol::Sha256Bytes + 2;
constexpr qsizetype ChunkFixedBytes = HeaderBytes + 8;

void appendU16(QByteArray &output, const std::uint16_t value) {
    output.append(static_cast<char>(value >> 8));
    output.append(static_cast<char>(value));
}

void appendU64(QByteArray &output, const std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8)
        output.append(static_cast<char>(value >> shift));
}

std::uint16_t readU16(const char *input) {
    const auto *bytes = reinterpret_cast<const unsigned char *>(input);
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(bytes[0]) << 8) | bytes[1]);
}

std::uint64_t readU64(const char *input) {
    const auto *bytes = reinterpret_cast<const unsigned char *>(input);
    std::uint64_t result = 0;
    for (int index = 0; index < 8; ++index)
        result = (result << 8) | bytes[index];
    return result;
}

bool validType(const std::uint8_t value) {
    return value >= static_cast<std::uint8_t>(AgentFileMessageType::Offer) &&
           value <= static_cast<std::uint8_t>(AgentFileMessageType::Cancel);
}

QByteArray header(const AgentFileMessageType type, const std::uint64_t transferId) {
    QByteArray output;
    output.reserve(HeaderBytes);
    output.append(Magic.data(), static_cast<qsizetype>(Magic.size()));
    output.append(static_cast<char>(Version));
    output.append(static_cast<char>(type));
    output.append(char{0});
    output.append(char{0});
    appendU64(output, transferId);
    return output;
}

} // namespace

bool AgentFileTransferProtocol::validFileName(const QStringView name) {
    if (name.isEmpty() || name == QStringView(u".") || name == QStringView(u".."))
        return false;
    for (const QChar character : name) {
        if (character == u'/' || character == u'\\' || character.isNull() ||
            character.category() == QChar::Other_Control)
            return false;
    }
    const QByteArray utf8 = name.toUtf8();
    return !utf8.isEmpty() && utf8.size() <= MaximumFileNameBytes &&
           QString::fromUtf8(utf8) == name;
}

std::optional<QByteArray> AgentFileTransferProtocol::offer(const std::uint64_t transferId,
                                                           const QStringView fileName,
                                                           const std::uint64_t fileSize,
                                                           const QByteArray &sha256) {
    if (transferId == 0 || !validFileName(fileName) || fileSize > MaximumFileBytes ||
        sha256.size() != Sha256Bytes)
        return std::nullopt;
    const QByteArray name = fileName.toUtf8();
    QByteArray output = header(AgentFileMessageType::Offer, transferId);
    output.reserve(OfferFixedBytes + name.size());
    appendU64(output, fileSize);
    output.append(sha256);
    appendU16(output, static_cast<std::uint16_t>(name.size()));
    output.append(name);
    return output;
}

std::optional<QByteArray> AgentFileTransferProtocol::simple(const AgentFileMessageType type,
                                                            const std::uint64_t transferId) {
    if (transferId == 0 || type == AgentFileMessageType::Offer ||
        type == AgentFileMessageType::Chunk)
        return std::nullopt;
    return header(type, transferId);
}

std::optional<QByteArray> AgentFileTransferProtocol::chunk(const std::uint64_t transferId,
                                                           const std::uint64_t offset,
                                                           const QByteArray &bytes) {
    if (transferId == 0 || bytes.isEmpty() || bytes.size() > MaximumChunkBytes ||
        offset > MaximumFileBytes ||
        static_cast<std::uint64_t>(bytes.size()) > MaximumFileBytes - offset)
        return std::nullopt;
    QByteArray output = header(AgentFileMessageType::Chunk, transferId);
    output.reserve(ChunkFixedBytes + bytes.size());
    appendU64(output, offset);
    output.append(bytes);
    return output;
}

std::optional<AgentFileMessage> AgentFileTransferProtocol::decode(const QByteArray &payload) {
    if (payload.size() < HeaderBytes ||
        !std::equal(Magic.begin(), Magic.end(), payload.constBegin()) ||
        static_cast<std::uint8_t>(payload[4]) != Version ||
        !validType(static_cast<std::uint8_t>(payload[5])) || payload[6] != 0 || payload[7] != 0)
        return std::nullopt;
    AgentFileMessage result;
    result.type = static_cast<AgentFileMessageType>(static_cast<std::uint8_t>(payload[5]));
    result.transferId = readU64(payload.constData() + 8);
    if (result.transferId == 0)
        return std::nullopt;

    if (result.type == AgentFileMessageType::Offer) {
        if (payload.size() < OfferFixedBytes)
            return std::nullopt;
        result.fileSize = readU64(payload.constData() + HeaderBytes);
        result.sha256 = payload.mid(HeaderBytes + 8, Sha256Bytes);
        const auto nameBytes = readU16(payload.constData() + HeaderBytes + 8 + Sha256Bytes);
        if (result.fileSize > MaximumFileBytes || nameBytes == 0 ||
            nameBytes > MaximumFileNameBytes || payload.size() != OfferFixedBytes + nameBytes)
            return std::nullopt;
        const QByteArray encodedName = payload.right(nameBytes);
        result.fileName = QString::fromUtf8(encodedName);
        if (result.fileName.toUtf8() != encodedName || !validFileName(result.fileName))
            return std::nullopt;
        return result;
    }

    if (result.type == AgentFileMessageType::Chunk) {
        if (payload.size() <= ChunkFixedBytes ||
            payload.size() > ChunkFixedBytes + MaximumChunkBytes)
            return std::nullopt;
        result.offset = readU64(payload.constData() + HeaderBytes);
        result.chunk = payload.mid(ChunkFixedBytes);
        if (result.offset > MaximumFileBytes ||
            static_cast<std::uint64_t>(result.chunk.size()) > MaximumFileBytes - result.offset)
            return std::nullopt;
        return result;
    }

    if (payload.size() != HeaderBytes)
        return std::nullopt;
    return result;
}

} // namespace remote::agent
