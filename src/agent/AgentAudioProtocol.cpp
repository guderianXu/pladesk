#include "agent/AgentAudioProtocol.h"

#include <algorithm>
#include <array>
#include <limits>

namespace remote::agent {
namespace {

constexpr std::array<char, 4> Magic{'R', 'A', 'U', '1'};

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

std::uint16_t readU16(const unsigned char *input) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(input[0]) << 8) | input[1]);
}

std::uint32_t readU32(const unsigned char *input) {
    return (static_cast<std::uint32_t>(input[0]) << 24) |
           (static_cast<std::uint32_t>(input[1]) << 16) |
           (static_cast<std::uint32_t>(input[2]) << 8) |
           static_cast<std::uint32_t>(input[3]);
}

} // namespace

bool AgentAudioProtocol::validSampleCount(const std::uint16_t samples) noexcept {
    // Valid Opus packet durations at 48 kHz: 2.5, 5, 10, 20, 40 and 60 ms.
    return samples == 120 || samples == 240 || samples == 480 || samples == 960 ||
           samples == 1'920 || samples == 2'880;
}

std::optional<QByteArray> AgentAudioProtocol::encode(const AgentAudioFrame &frame) {
    if (frame.codec != AgentAudioCodecId::Opus || (frame.channels != 1 && frame.channels != 2) ||
        !validSampleCount(frame.sampleCount) || frame.payload.isEmpty() ||
        frame.payload.size() > MaximumPayloadBytes)
        return std::nullopt;

    QByteArray packet;
    packet.reserve(HeaderBytes + frame.payload.size());
    packet.append(Magic.data(), static_cast<qsizetype>(Magic.size()));
    packet.append(static_cast<char>(frame.codec));
    packet.append(static_cast<char>(frame.channels));
    appendU16(packet, frame.sampleCount);
    appendU32(packet, frame.sequence);
    appendU32(packet, frame.timestamp);
    appendU32(packet, static_cast<std::uint32_t>(frame.payload.size()));
    packet.append(frame.payload);
    return packet;
}

std::optional<AgentAudioFrame> AgentAudioProtocol::decode(const QByteArray &packet) {
    if (packet.size() < HeaderBytes ||
        !std::equal(Magic.cbegin(), Magic.cend(), packet.cbegin()))
        return std::nullopt;
    const auto *bytes = reinterpret_cast<const unsigned char *>(packet.constData());
    AgentAudioFrame frame;
    frame.codec = static_cast<AgentAudioCodecId>(bytes[4]);
    frame.channels = bytes[5];
    frame.sampleCount = readU16(bytes + 6);
    frame.sequence = readU32(bytes + 8);
    frame.timestamp = readU32(bytes + 12);
    const std::uint32_t payloadSize = readU32(bytes + 16);
    if (frame.codec != AgentAudioCodecId::Opus ||
        (frame.channels != 1 && frame.channels != 2) ||
        !validSampleCount(frame.sampleCount) || payloadSize == 0 ||
        payloadSize > static_cast<std::uint32_t>(MaximumPayloadBytes) ||
        payloadSize > static_cast<std::uint32_t>(std::numeric_limits<qsizetype>::max()) ||
        packet.size() != HeaderBytes + static_cast<qsizetype>(payloadSize))
        return std::nullopt;
    frame.payload = packet.mid(HeaderBytes, static_cast<qsizetype>(payloadSize));
    return frame;
}

} // namespace remote::agent
