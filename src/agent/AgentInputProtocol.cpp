#include "AgentInputProtocol.h"

#include <algorithm>
#include <array>
#include <limits>

namespace remote::agent {
namespace {

using namespace AgentInputProtocol;

void appendU16(QByteArray &bytes, const std::uint16_t value) {
    bytes.append(static_cast<char>(value >> 8));
    bytes.append(static_cast<char>(value));
}
void appendU64(QByteArray &bytes, const std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8)
        bytes.append(static_cast<char>(value >> shift));
}
void appendU32(QByteArray &bytes, const std::uint32_t value) {
    bytes.append(static_cast<char>(value >> 24));
    bytes.append(static_cast<char>(value >> 16));
    bytes.append(static_cast<char>(value >> 8));
    bytes.append(static_cast<char>(value));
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
    for (int index = 0; index != 8; ++index)
        value = (value << 8) | bytes[index];
    return value;
}

bool validUsage(const std::uint16_t usage) {
    // USB HID Usage Tables: keyboard/keypad usages, including modifier usages E0-E7.
    return (usage >= 0x04 && usage <= 0xa4) || (usage >= 0xb0 && usage <= 0xdd) ||
           (usage >= 0xe0 && usage <= 0xe7);
}

bool validUtf8CommittedText(const QByteArray &text) {
    const auto *input = reinterpret_cast<const unsigned char *>(text.constData());
    const auto size = static_cast<std::size_t>(text.size());
    if (size == 0 || size > MaximumTextBytes)
        return false;
    for (std::size_t at = 0; at < size;) {
        const auto first = input[at++];
        std::uint32_t codepoint = 0;
        int continuation = 0;
        if (first <= 0x7f) {
            codepoint = first;
        } else if (first >= 0xc2 && first <= 0xdf) {
            codepoint = first & 0x1f;
            continuation = 1;
        } else if (first >= 0xe0 && first <= 0xef) {
            codepoint = first & 0x0f;
            continuation = 2;
        } else if (first >= 0xf0 && first <= 0xf4) {
            codepoint = first & 0x07;
            continuation = 3;
        } else {
            return false;
        }
        if (at + static_cast<std::size_t>(continuation) > size)
            return false;
        for (int index = 0; index < continuation; ++index) {
            const auto byte = input[at++];
            if ((byte & 0xc0) != 0x80)
                return false;
            codepoint = (codepoint << 6) | (byte & 0x3f);
        }
        if ((continuation == 2 && codepoint < 0x800) ||
            (continuation == 3 && codepoint < 0x10000) || codepoint > 0x10ffff ||
            (codepoint >= 0xd800 && codepoint <= 0xdfff) || codepoint <= 0x1f ||
            (codepoint >= 0x7f && codepoint <= 0x9f))
            return false;
    }
    return true;
}

bool validMessage(const AgentInputMessage &message) {
    if (message.sequence == 0)
        return false;
    switch (message.type) {
    case AgentInputType::PointerMove:
    case AgentInputType::ReleaseAll:
        return true;
    case AgentInputType::PointerButton: {
        const auto bit = static_cast<std::uint8_t>(message.pointerButton.button) - 1;
        return message.pointerButton.button >= AgentPointerButton::Primary &&
               message.pointerButton.button <= AgentPointerButton::Forward &&
               (message.pointerButton.action == AgentButtonAction::Press ||
                message.pointerButton.action == AgentButtonAction::Release) &&
               (message.pointerButton.buttons & ~MaximumButtonMask) == 0 &&
               (((message.pointerButton.buttons >> bit) & 1U) ==
                (message.pointerButton.action == AgentButtonAction::Press));
    }
    case AgentInputType::Wheel:
        return message.wheel.horizontal >= -MaximumWheelDetents &&
               message.wheel.horizontal <= MaximumWheelDetents &&
               message.wheel.vertical >= -MaximumWheelDetents &&
               message.wheel.vertical <= MaximumWheelDetents &&
               (message.wheel.horizontal != 0 || message.wheel.vertical != 0);
    case AgentInputType::Key:
        return validUsage(message.key.usage) &&
               (message.key.modifiers & ~MaximumModifiers) == 0 &&
               (message.key.action == AgentKeyAction::Press ||
                message.key.action == AgentKeyAction::Release ||
                message.key.action == AgentKeyAction::Repeat);
    case AgentInputType::Text:
        return validUtf8CommittedText(message.text.utf8);
    }
    return false;
}

void appendHeader(QByteArray &wire, const AgentInputMessage &message,
                  const std::uint16_t payloadLength) {
    wire.reserve(static_cast<qsizetype>(WireHeaderSize + payloadLength));
    for (const auto byte : Magic)
        wire.append(static_cast<char>(byte));
    wire.append(static_cast<char>(Version));
    wire.append(static_cast<char>(message.type));
    appendU16(wire, static_cast<std::uint16_t>(WireHeaderSize));
    appendU64(wire, message.sequence);
    appendU64(wire, 0);
    appendU16(wire, payloadLength);
    appendU16(wire, 0);
    appendU32(wire, 0);
}

} // namespace

std::optional<QByteArray> AgentInputProtocol::encode(const AgentInputMessage &message) {
    if (!validMessage(message))
        return std::nullopt;

    QByteArray payload;
    switch (message.type) {
    case AgentInputType::PointerMove:
        appendU16(payload, message.pointerMove.x);
        appendU16(payload, message.pointerMove.y);
        appendU32(payload, 0);
        break;
    case AgentInputType::PointerButton:
        payload.append(static_cast<char>(message.pointerButton.button));
        payload.append(static_cast<char>(message.pointerButton.action));
        payload.append(static_cast<char>(message.pointerButton.buttons));
        payload.append('\0');
        appendU16(payload, message.pointerButton.x);
        appendU16(payload, message.pointerButton.y);
        break;
    case AgentInputType::Wheel:
        appendU16(payload, static_cast<std::uint16_t>(message.wheel.horizontal));
        appendU16(payload, static_cast<std::uint16_t>(message.wheel.vertical));
        appendU16(payload, message.wheel.x);
        appendU16(payload, message.wheel.y);
        break;
    case AgentInputType::Key:
        appendU16(payload, message.key.usage);
        appendU16(payload, message.key.modifiers);
        payload.append(static_cast<char>(message.key.action));
        payload.append('\0');
        appendU16(payload, 0);
        break;
    case AgentInputType::Text:
        appendU16(payload, static_cast<std::uint16_t>(message.text.utf8.size()));
        appendU16(payload, 0);
        payload.append(message.text.utf8);
        break;
    case AgentInputType::ReleaseAll:
        break;
    }
    if (payload.size() > static_cast<qsizetype>(MaximumMessageBytes - WireHeaderSize))
        return std::nullopt;
    QByteArray wire;
    appendHeader(wire, message, static_cast<std::uint16_t>(payload.size()));
    wire.append(payload);
    return wire;
}

std::optional<AgentInputMessage> AgentInputProtocol::decode(const QByteArray &wire) {
    const auto size = static_cast<std::size_t>(wire.size());
    if (size < WireHeaderSize || size > MaximumMessageBytes)
        return std::nullopt;
    const auto *bytes = reinterpret_cast<const unsigned char *>(wire.constData());
    if (!std::equal(Magic.begin(), Magic.end(), bytes) || bytes[4] != Version ||
        readU16(bytes + 6) != WireHeaderSize || readU64(bytes + 16) != 0 ||
        readU16(bytes + 26) != 0 || readU32(bytes + 28) != 0)
        return std::nullopt;
    const auto payloadLength = readU16(bytes + 24);
    if (payloadLength != size - WireHeaderSize)
        return std::nullopt;
    AgentInputMessage message;
    message.type = static_cast<AgentInputType>(bytes[5]);
    message.sequence = readU64(bytes + 8);
    const auto *payload = bytes + WireHeaderSize;
    switch (message.type) {
    case AgentInputType::PointerMove:
        if (payloadLength != 8 || readU32(payload + 4) != 0)
            return std::nullopt;
        message.pointerMove = {readU16(payload), readU16(payload + 2)};
        break;
    case AgentInputType::PointerButton:
        if (payloadLength != 8 || payload[3] != 0)
            return std::nullopt;
        message.pointerButton = {static_cast<AgentPointerButton>(payload[0]),
                                 static_cast<AgentButtonAction>(payload[1]), payload[2],
                                 readU16(payload + 4), readU16(payload + 6)};
        break;
    case AgentInputType::Wheel:
        if (payloadLength != 8)
            return std::nullopt;
        message.wheel = {static_cast<std::int16_t>(readU16(payload)),
                         static_cast<std::int16_t>(readU16(payload + 2)),
                         readU16(payload + 4), readU16(payload + 6)};
        break;
    case AgentInputType::Key:
        if (payloadLength != 8 || payload[5] != 0 || readU16(payload + 6) != 0)
            return std::nullopt;
        message.key = {readU16(payload), readU16(payload + 2),
                       static_cast<AgentKeyAction>(payload[4])};
        break;
    case AgentInputType::Text: {
        if (payloadLength < 5 || readU16(payload) != payloadLength - 4 ||
            readU16(payload + 2) != 0)
            return std::nullopt;
        message.text.utf8 = QByteArray(reinterpret_cast<const char *>(payload + 4),
                                       payloadLength - 4);
        break;
    }
    case AgentInputType::ReleaseAll:
        if (payloadLength != 0)
            return std::nullopt;
        break;
    default:
        return std::nullopt;
    }
    if (!validMessage(message))
        return std::nullopt;
    return message;
}

AgentInputReceiveResult AgentInputReceiver::ingest(const QByteArray &wire,
                                                   const std::uint64_t nowMilliseconds,
                                                   AgentInputMessage *message) {
    if (message)
        *message = {};
    const auto decoded = AgentInputProtocol::decode(wire);
    if (!decoded)
        return AgentInputReceiveResult::Rejected;
    if (decoded->sequence == m_lastSequence)
        return AgentInputReceiveResult::Duplicate;
    if (decoded->sequence < m_lastSequence)
        return AgentInputReceiveResult::Stale;
    if (!m_hasRateWindow || nowMilliseconds < m_windowStartMilliseconds ||
        nowMilliseconds - m_windowStartMilliseconds >= 1000) {
        m_hasRateWindow = true;
        m_windowStartMilliseconds = nowMilliseconds;
        m_eventsInWindow = 0;
        m_wheelEventsInWindow = 0;
        m_textEventsInWindow = 0;
    }
    if (m_eventsInWindow >= MaximumEventsPerSecond ||
        (decoded->type == AgentInputType::Wheel &&
         m_wheelEventsInWindow >= MaximumWheelEventsPerSecond) ||
        (decoded->type == AgentInputType::Text &&
         m_textEventsInWindow >= MaximumTextEventsPerSecond))
        return AgentInputReceiveResult::RateLimited;
    ++m_eventsInWindow;
    if (decoded->type == AgentInputType::Wheel)
        ++m_wheelEventsInWindow;
    if (decoded->type == AgentInputType::Text)
        ++m_textEventsInWindow;
    m_lastSequence = decoded->sequence;
    if (message)
        *message = *decoded;
    return AgentInputReceiveResult::Accepted;
}

void AgentInputReceiver::reset() noexcept {
    m_lastSequence = 0;
    m_windowStartMilliseconds = 0;
    m_hasRateWindow = false;
    m_eventsInWindow = 0;
    m_wheelEventsInWindow = 0;
    m_textEventsInWindow = 0;
}

} // namespace remote::agent
