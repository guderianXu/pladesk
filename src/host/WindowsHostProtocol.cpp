#include "host/WindowsHostProtocol.h"

#include <algorithm>

namespace remote::host {
namespace {

void appendU16(std::vector<std::uint8_t> &output, const std::uint16_t value) {
    output.push_back(static_cast<std::uint8_t>(value));
    output.push_back(static_cast<std::uint8_t>(value >> 8U));
}

void appendU32(std::vector<std::uint8_t> &output, const std::uint32_t value) {
    for (unsigned int shift = 0; shift < 32; shift += 8)
        output.push_back(static_cast<std::uint8_t>(value >> shift));
}

std::uint16_t readU16(const std::span<const std::uint8_t> input, const std::size_t offset) {
    return static_cast<std::uint16_t>(input[offset]) |
           (static_cast<std::uint16_t>(input[offset + 1]) << 8U);
}

std::uint32_t readU32(const std::span<const std::uint8_t> input, const std::size_t offset) {
    std::uint32_t value = 0;
    for (unsigned int index = 0; index < 4; ++index)
        value |= static_cast<std::uint32_t>(input[offset + index]) << (index * 8U);
    return value;
}

bool isKnownRole(const WindowsHostRole role) {
    return role == WindowsHostRole::Service || role == WindowsHostRole::SessionHost;
}

} // namespace

bool WindowsHostProtocol::isValidHello(const WindowsHostHello &hello) noexcept {
    return isKnownRole(hello.role) && hello.processId != 0 && hello.creatorProcessId != 0 &&
           std::any_of(hello.nonce.cbegin(), hello.nonce.cend(),
                       [](const std::uint8_t value) { return value != 0; });
}

std::vector<std::uint8_t> WindowsHostProtocol::encodeHello(const WindowsHostHello &hello) {
    if (!isValidHello(hello))
        return {};

    std::vector<std::uint8_t> result;
    result.reserve(HeaderSize + HelloPayloadSize);
    appendU32(result, Magic);
    appendU16(result, Version);
    appendU16(result, static_cast<std::uint16_t>(WindowsHostMessageType::Hello));
    appendU32(result, HelloPayloadSize);
    result.push_back(static_cast<std::uint8_t>(hello.role));
    appendU32(result, hello.processId);
    appendU32(result, hello.sessionId);
    appendU32(result, hello.creatorProcessId);
    result.insert(result.end(), hello.nonce.cbegin(), hello.nonce.cend());
    return result;
}

WindowsHostDecodedMessage WindowsHostProtocol::decode(
    const std::span<const std::uint8_t> packet) noexcept {
    WindowsHostDecodedMessage result;
    if (packet.size() < HeaderSize) {
        result.error = WindowsHostProtocolError::TooShort;
        return result;
    }
    if (readU32(packet, 0) != Magic) {
        result.error = WindowsHostProtocolError::InvalidMagic;
        return result;
    }
    if (readU16(packet, 4) != Version) {
        result.error = WindowsHostProtocolError::UnsupportedVersion;
        return result;
    }
    const auto payloadLength = static_cast<std::size_t>(readU32(packet, 8));
    if (payloadLength > MaximumPayloadBytes) {
        result.error = WindowsHostProtocolError::PayloadTooLarge;
        return result;
    }
    if (packet.size() != HeaderSize + payloadLength) {
        result.error = WindowsHostProtocolError::LengthMismatch;
        return result;
    }
    if (readU16(packet, 6) != static_cast<std::uint16_t>(WindowsHostMessageType::Hello)) {
        result.error = WindowsHostProtocolError::UnknownMessageType;
        return result;
    }
    if (payloadLength != HelloPayloadSize) {
        result.error = WindowsHostProtocolError::InvalidHello;
        return result;
    }

    WindowsHostHello hello;
    hello.role = static_cast<WindowsHostRole>(packet[HeaderSize]);
    hello.processId = readU32(packet, HeaderSize + 1);
    hello.sessionId = readU32(packet, HeaderSize + 5);
    hello.creatorProcessId = readU32(packet, HeaderSize + 9);
    std::copy_n(packet.begin() + static_cast<std::ptrdiff_t>(HeaderSize + 13), hello.nonce.size(),
                hello.nonce.begin());
    if (!isValidHello(hello)) {
        result.error = WindowsHostProtocolError::InvalidHello;
        return result;
    }
    result.error = WindowsHostProtocolError::None;
    result.hello = hello;
    return result;
}

} // namespace remote::host
