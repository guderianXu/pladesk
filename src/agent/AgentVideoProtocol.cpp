#include "AgentVideoProtocol.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace remote::agent {
namespace {

using namespace AgentVideoProtocol;

struct ParsedChunk {
    AgentVideoCodec codec = AgentVideoCodec::Jpeg;
    std::uint64_t frameId = 0;
    std::uint64_t captureTimestampMicros = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t totalEncodedBytes = 0;
    std::uint32_t chunkIndex = 0;
    std::uint32_t chunkCount = 0;
    std::uint32_t chunkBytes = 0;
};

void appendU16(QByteArray &output, const std::uint16_t value) {
    output.append(static_cast<char>(value >> 8));
    output.append(static_cast<char>(value));
}

void appendU32(QByteArray &output, const std::uint32_t value) {
    output.append(static_cast<char>(value >> 24));
    output.append(static_cast<char>(value >> 16));
    output.append(static_cast<char>(value >> 8));
    output.append(static_cast<char>(value));
}

void appendU64(QByteArray &output, const std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8)
        output.append(static_cast<char>(value >> shift));
}

std::uint32_t readU32(const unsigned char *input) {
    return (static_cast<std::uint32_t>(input[0]) << 24) |
           (static_cast<std::uint32_t>(input[1]) << 16) |
           (static_cast<std::uint32_t>(input[2]) << 8) |
           static_cast<std::uint32_t>(input[3]);
}

std::uint64_t readU64(const unsigned char *input) {
    std::uint64_t result = 0;
    for (int index = 0; index < 8; ++index)
        result = (result << 8) | input[index];
    return result;
}

bool validDimensions(const std::uint32_t width, const std::uint32_t height) {
    if (width == 0 || height == 0 || width > MaximumWidth || height > MaximumHeight)
        return false;
    return static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) <=
           MaximumPixels;
}

bool validCodec(const AgentVideoCodec codec) noexcept {
    return codec == AgentVideoCodec::Jpeg || codec == AgentVideoCodec::H264 ||
           codec == AgentVideoCodec::Hevc;
}

bool hasAnnexBStartCode(const QByteArray &encoded) noexcept {
    const auto size = static_cast<std::size_t>(encoded.size());
    if (size < 4)
        return false;
    const auto *bytes = reinterpret_cast<const unsigned char *>(encoded.constData());
    if (bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 0 && bytes[3] == 1)
        return size > 4;
    if (bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 1)
        return size > 3;
    return false;
}

bool validEncodedPayload(const AgentVideoCodec codec, const QByteArray &encoded) noexcept {
    if (encoded.isEmpty())
        return false;
    if (codec == AgentVideoCodec::Jpeg)
        return true;
    return (codec == AgentVideoCodec::H264 || codec == AgentVideoCodec::Hevc) &&
           hasAnnexBStartCode(encoded);
}

bool parseChunk(const QByteArray &payload, ParsedChunk &result) {
    const auto payloadSize = static_cast<std::size_t>(payload.size());
    if (payloadSize < WireHeaderSize || payloadSize > MaximumDataChannelPayload)
        return false;

    const auto *bytes = reinterpret_cast<const unsigned char *>(payload.constData());
    if (!std::equal(Magic.begin(), Magic.end(), bytes) || bytes[4] != Version ||
        bytes[6] != static_cast<unsigned char>(WireHeaderSize >> 8) ||
        bytes[7] != static_cast<unsigned char>(WireHeaderSize) ||
        readU32(bytes + 48) != 0)
        return false;

    const auto codec = static_cast<AgentVideoCodec>(bytes[5]);
    if (!validCodec(codec))
        return false;

    result.codec = codec;
    result.frameId = readU64(bytes + 8);
    result.captureTimestampMicros = readU64(bytes + 16);
    result.width = readU32(bytes + 24);
    result.height = readU32(bytes + 28);
    result.totalEncodedBytes = readU32(bytes + 32);
    result.chunkIndex = readU32(bytes + 36);
    result.chunkCount = readU32(bytes + 40);
    result.chunkBytes = readU32(bytes + 44);

    if (result.frameId == 0 || !validDimensions(result.width, result.height) ||
        result.totalEncodedBytes == 0 ||
        result.totalEncodedBytes > MaximumEncodedFrameBytes || result.chunkCount == 0 ||
        result.chunkCount > MaximumChunkCount || result.chunkCount > result.totalEncodedBytes ||
        result.chunkIndex >= result.chunkCount || result.chunkBytes == 0 ||
        result.chunkBytes > MaximumChunkBytes || result.chunkBytes > result.totalEncodedBytes)
        return false;

    if (result.chunkBytes > std::numeric_limits<std::size_t>::max() - WireHeaderSize)
        return false;
    return payloadSize == WireHeaderSize + static_cast<std::size_t>(result.chunkBytes);
}

void appendHeader(QByteArray &output, const AgentVideoFrame &frame,
                  const std::uint32_t totalEncodedBytes, const std::uint32_t chunkIndex,
                  const std::uint32_t chunkCount, const std::uint32_t chunkBytes) {
    output.reserve(static_cast<qsizetype>(WireHeaderSize + chunkBytes));
    for (const auto byte : Magic)
        output.append(static_cast<char>(byte));
    output.append(static_cast<char>(Version));
    output.append(static_cast<char>(frame.codec));
    appendU16(output, static_cast<std::uint16_t>(WireHeaderSize));
    appendU64(output, frame.frameId);
    appendU64(output, frame.captureTimestampMicros);
    appendU32(output, frame.width);
    appendU32(output, frame.height);
    appendU32(output, totalEncodedBytes);
    appendU32(output, chunkIndex);
    appendU32(output, chunkCount);
    appendU32(output, chunkBytes);
    appendU32(output, 0);
}

} // namespace

std::optional<std::vector<QByteArray>>
AgentVideoFragmenter::fragment(const AgentVideoFrame &frame) {
    if (!validCodec(frame.codec) || frame.frameId == 0 || frame.frameId <= m_lastFrameId ||
        !validDimensions(frame.width, frame.height) || !validEncodedPayload(frame.codec, frame.encoded))
        return std::nullopt;

    const auto encodedSize = static_cast<std::size_t>(frame.encoded.size());
    if (encodedSize > MaximumEncodedFrameBytes || encodedSize > std::numeric_limits<std::uint32_t>::max())
        return std::nullopt;

    const auto chunkCount =
        (encodedSize + MaximumChunkBytes - 1) / MaximumChunkBytes;
    if (chunkCount == 0 || chunkCount > MaximumChunkCount)
        return std::nullopt;

    std::vector<QByteArray> result;
    result.reserve(chunkCount);
    for (std::size_t index = 0; index < chunkCount; ++index) {
        const auto offset = index * MaximumChunkBytes;
        const auto chunkBytes = std::min(MaximumChunkBytes, encodedSize - offset);
        if (WireHeaderSize + chunkBytes >= MaximumDataChannelPayload)
            return std::nullopt;

        QByteArray payload;
        appendHeader(payload, frame, static_cast<std::uint32_t>(encodedSize),
                     static_cast<std::uint32_t>(index), static_cast<std::uint32_t>(chunkCount),
                     static_cast<std::uint32_t>(chunkBytes));
        payload.append(frame.encoded.constData() + static_cast<qsizetype>(offset),
                       static_cast<qsizetype>(chunkBytes));
        if (payload.size() != static_cast<qsizetype>(WireHeaderSize + chunkBytes))
            return std::nullopt;
        result.push_back(std::move(payload));
    }

    m_lastFrameId = frame.frameId;
    return result;
}

AgentVideoPushResult AgentVideoReassembler::ingest(const QByteArray &payload,
                                                   AgentVideoFrame *completedFrame) {
    if (completedFrame)
        *completedFrame = {};

    ParsedChunk chunk;
    if (!parseChunk(payload, chunk))
        return AgentVideoPushResult::Rejected;

    if (chunk.frameId <= m_lastDeliveredFrameId)
        return AgentVideoPushResult::Stale;
    if (m_pending && chunk.frameId < m_pending->frameId)
        return AgentVideoPushResult::Stale;

    if (!m_pending || chunk.frameId > m_pending->frameId) {
        m_pending.reset();
        PendingFrame pending;
        pending.codec = chunk.codec;
        pending.frameId = chunk.frameId;
        pending.captureTimestampMicros = chunk.captureTimestampMicros;
        pending.width = chunk.width;
        pending.height = chunk.height;
        pending.totalEncodedBytes = chunk.totalEncodedBytes;
        pending.chunkCount = chunk.chunkCount;
        pending.chunks.resize(chunk.chunkCount);
        pending.received.assign(chunk.chunkCount, 0);
        m_pending = std::move(pending);
    } else if (!(m_pending->codec == chunk.codec && m_pending->frameId == chunk.frameId &&
                 m_pending->captureTimestampMicros == chunk.captureTimestampMicros &&
                 m_pending->width == chunk.width && m_pending->height == chunk.height &&
                 m_pending->totalEncodedBytes == chunk.totalEncodedBytes &&
                 m_pending->chunkCount == chunk.chunkCount)) {
        m_pending.reset();
        return AgentVideoPushResult::Rejected;
    }

    auto &pending = *m_pending;
    if (pending.received[chunk.chunkIndex] != 0) {
        const auto &existing = pending.chunks[chunk.chunkIndex];
        const auto *incoming = payload.constData() + static_cast<qsizetype>(WireHeaderSize);
        if (existing.size() == static_cast<qsizetype>(chunk.chunkBytes) &&
            std::memcmp(existing.constData(), incoming, chunk.chunkBytes) == 0)
            return AgentVideoPushResult::Duplicate;
        m_pending.reset();
        return AgentVideoPushResult::Rejected;
    }

    if (pending.receivedBytes > pending.totalEncodedBytes - chunk.chunkBytes) {
        m_pending.reset();
        return AgentVideoPushResult::Rejected;
    }

    const auto *chunkData = payload.constData() + static_cast<qsizetype>(WireHeaderSize);
    pending.chunks[chunk.chunkIndex] =
        QByteArray(chunkData, static_cast<qsizetype>(chunk.chunkBytes));
    pending.received[chunk.chunkIndex] = 1;
    ++pending.receivedChunkCount;
    pending.receivedBytes += chunk.chunkBytes;

    if (pending.receivedChunkCount != pending.chunkCount)
        return AgentVideoPushResult::Accepted;
    if (pending.receivedBytes != pending.totalEncodedBytes) {
        m_pending.reset();
        return AgentVideoPushResult::Rejected;
    }

    AgentVideoFrame completed;
    completed.codec = pending.codec;
    completed.frameId = pending.frameId;
    completed.captureTimestampMicros = pending.captureTimestampMicros;
    completed.width = pending.width;
    completed.height = pending.height;
    completed.encoded.reserve(static_cast<qsizetype>(pending.totalEncodedBytes));
    for (const auto &part : pending.chunks)
        completed.encoded.append(part);
    if (completed.encoded.size() != static_cast<qsizetype>(pending.totalEncodedBytes)) {
        m_pending.reset();
        return AgentVideoPushResult::Rejected;
    }
    if (!validEncodedPayload(completed.codec, completed.encoded)) {
        m_pending.reset();
        return AgentVideoPushResult::Rejected;
    }

    m_lastDeliveredFrameId = pending.frameId;
    m_pending.reset();
    if (completedFrame)
        *completedFrame = std::move(completed);
    return AgentVideoPushResult::Completed;
}

void AgentVideoReassembler::reset() noexcept {
    m_pending.reset();
    m_lastDeliveredFrameId = 0;
}

} // namespace remote::agent
