#include "AgentGamepadProtocol.h"

#include <algorithm>

namespace remote::agent {
namespace {

void appendU16(QByteArray &wire, const std::uint16_t value) {
    wire.append(static_cast<char>(value >> 8));
    wire.append(static_cast<char>(value));
}

void appendU32(QByteArray &wire, const std::uint32_t value) {
    wire.append(static_cast<char>(value >> 24));
    wire.append(static_cast<char>(value >> 16));
    wire.append(static_cast<char>(value >> 8));
    wire.append(static_cast<char>(value));
}

void appendU64(QByteArray &wire, const std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8)
        wire.append(static_cast<char>(value >> shift));
}

std::uint16_t readU16(const unsigned char *bytes) {
    return (static_cast<std::uint16_t>(bytes[0]) << 8) | bytes[1];
}

std::uint32_t readU32(const unsigned char *bytes) {
    return (static_cast<std::uint32_t>(bytes[0]) << 24) |
           (static_cast<std::uint32_t>(bytes[1]) << 16) |
           (static_cast<std::uint32_t>(bytes[2]) << 8) | bytes[3];
}

std::uint64_t readU64(const unsigned char *bytes) {
    std::uint64_t value = 0;
    for (int index = 0; index < 8; ++index)
        value = (value << 8) | bytes[index];
    return value;
}

bool reservedZero(const unsigned char *bytes, const std::size_t begin, const std::size_t end) {
    return std::all_of(bytes + begin, bytes + end,
                       [](const unsigned char value) { return value == 0; });
}

} // namespace

std::optional<QByteArray> AgentGamepadProtocol::encode(const AgentGamepadMessage &message) {
    if (message.sequence == 0 || message.slot >= MaximumSlots)
        return std::nullopt;
    if (message.type == AgentGamepadMessageType::State && message.state.slot != message.slot)
        return std::nullopt;
    if (message.type == AgentGamepadMessageType::Feedback &&
        (message.feedback.slot != message.slot ||
         message.feedback.durationMilliseconds > MaximumFeedbackDurationMilliseconds))
        return std::nullopt;
    if (message.type != AgentGamepadMessageType::State &&
        message.type != AgentGamepadMessageType::Feedback &&
        message.type != AgentGamepadMessageType::ReleaseAll)
        return std::nullopt;

    QByteArray wire;
    wire.reserve(static_cast<qsizetype>(WireSize));
    for (const auto byte : Magic)
        wire.append(static_cast<char>(byte));
    wire.append(static_cast<char>(Version));
    wire.append(static_cast<char>(message.type));
    wire.append(static_cast<char>(message.slot));
    wire.append('\0');
    appendU64(wire, message.sequence);

    if (message.type == AgentGamepadMessageType::State) {
        wire.append(message.state.connected ? '\1' : '\0');
        wire.append(static_cast<char>(message.state.leftTrigger));
        wire.append(static_cast<char>(message.state.rightTrigger));
        wire.append('\0');
        appendU32(wire, message.state.buttons);
        appendU16(wire, static_cast<std::uint16_t>(message.state.leftX));
        appendU16(wire, static_cast<std::uint16_t>(message.state.leftY));
        appendU16(wire, static_cast<std::uint16_t>(message.state.rightX));
        appendU16(wire, static_cast<std::uint16_t>(message.state.rightY));
        wire.append(QByteArray(8, '\0'));
    } else if (message.type == AgentGamepadMessageType::Feedback) {
        appendU16(wire, message.feedback.lowFrequencyMotor);
        appendU16(wire, message.feedback.highFrequencyMotor);
        appendU16(wire, message.feedback.durationMilliseconds);
        wire.append(QByteArray(18, '\0'));
    } else {
        wire.append(QByteArray(24, '\0'));
    }
    return wire.size() == static_cast<qsizetype>(WireSize) ? std::optional<QByteArray>(wire)
                                                           : std::nullopt;
}

std::optional<AgentGamepadMessage> AgentGamepadProtocol::decode(const QByteArray &wire) {
    if (wire.size() != static_cast<qsizetype>(WireSize))
        return std::nullopt;
    const auto *bytes = reinterpret_cast<const unsigned char *>(wire.constData());
    if (!std::equal(Magic.begin(), Magic.end(), bytes) || bytes[4] != Version || bytes[6] >= MaximumSlots ||
        bytes[7] != 0)
        return std::nullopt;
    AgentGamepadMessage message;
    message.type = static_cast<AgentGamepadMessageType>(bytes[5]);
    message.slot = bytes[6];
    message.sequence = readU64(bytes + 8);
    if (message.sequence == 0)
        return std::nullopt;

    switch (message.type) {
    case AgentGamepadMessageType::State:
        if (bytes[16] > 1 || bytes[19] != 0)
            return std::nullopt;
        message.state = {message.slot,
                         bytes[16] == 1,
                         readU32(bytes + 20),
                         bytes[17],
                         bytes[18],
                         static_cast<std::int16_t>(readU16(bytes + 24)),
                         static_cast<std::int16_t>(readU16(bytes + 26)),
                         static_cast<std::int16_t>(readU16(bytes + 28)),
                         static_cast<std::int16_t>(readU16(bytes + 30))};
        // The axis fields occupy bytes 24..31, leaving bytes 32..39 reserved.
        if (!reservedZero(bytes, 32, WireSize))
            return std::nullopt;
        break;
    case AgentGamepadMessageType::Feedback:
        if (!reservedZero(bytes, 22, WireSize))
            return std::nullopt;
        message.feedback = {message.slot, readU16(bytes + 16), readU16(bytes + 18),
                            readU16(bytes + 20)};
        if (message.feedback.durationMilliseconds > MaximumFeedbackDurationMilliseconds)
            return std::nullopt;
        break;
    case AgentGamepadMessageType::ReleaseAll:
        if (!reservedZero(bytes, 16, WireSize))
            return std::nullopt;
        break;
    default:
        return std::nullopt;
    }
    return message;
}

AgentGamepadReceiveResult AgentGamepadReceiver::ingest(const QByteArray &wire,
                                                       const std::uint64_t nowMilliseconds,
                                                       AgentGamepadMessage *message) {
    if (message)
        *message = {};
    const auto decoded = AgentGamepadProtocol::decode(wire);
    if (!decoded)
        return AgentGamepadReceiveResult::Rejected;
    auto &slot = m_slots[decoded->slot];
    if (decoded->sequence == slot.lastSequence)
        return AgentGamepadReceiveResult::Duplicate;
    if (decoded->sequence < slot.lastSequence)
        return AgentGamepadReceiveResult::Stale;
    if (!slot.hasRateWindow || nowMilliseconds < slot.windowStartMilliseconds ||
        nowMilliseconds - slot.windowStartMilliseconds >= 1000) {
        slot.hasRateWindow = true;
        slot.windowStartMilliseconds = nowMilliseconds;
        slot.messagesInWindow = 0;
    }
    if (slot.messagesInWindow >= AgentGamepadProtocol::MaximumMessagesPerSecondPerSlot)
        return AgentGamepadReceiveResult::RateLimited;
    ++slot.messagesInWindow;
    slot.lastSequence = decoded->sequence;
    if (message)
        *message = *decoded;
    return AgentGamepadReceiveResult::Accepted;
}

void AgentGamepadReceiver::reset() noexcept {
    m_slots = {};
}

} // namespace remote::agent
