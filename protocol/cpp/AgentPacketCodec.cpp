#include "AgentPacketCodec.h"

#include "AgentCrypto.h"

#include <openssl/evp.h>
#include <openssl/kdf.h>

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace remote::agent {
namespace {

constexpr std::array<unsigned char, 4> Magic{'R', 'A', 'G', '1'};
constexpr unsigned char Version = 1;
constexpr std::size_t HeaderSize = 20;
constexpr std::size_t TagSize = 16;

using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;
using KeyContext = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;

void appendU32(std::vector<unsigned char> &output, const std::uint32_t value) {
    output.push_back(static_cast<unsigned char>(value >> 24));
    output.push_back(static_cast<unsigned char>(value >> 16));
    output.push_back(static_cast<unsigned char>(value >> 8));
    output.push_back(static_cast<unsigned char>(value));
}

void appendU64(std::vector<unsigned char> &output, const std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8)
        output.push_back(static_cast<unsigned char>(value >> shift));
}

std::uint32_t readU32(const unsigned char *input) {
    return (static_cast<std::uint32_t>(input[0]) << 24) |
           (static_cast<std::uint32_t>(input[1]) << 16) |
           (static_cast<std::uint32_t>(input[2]) << 8) | input[3];
}

std::uint64_t readU64(const unsigned char *input) {
    std::uint64_t result = 0;
    for (int index = 0; index < 8; ++index)
        result = (result << 8) | input[index];
    return result;
}

std::vector<unsigned char> derive(std::span<const unsigned char> mediaKey,
                                  const std::string_view label) {
    KeyContext context(EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr), &EVP_PKEY_CTX_free);
    if (!context || EVP_PKEY_derive_init(context.get()) != 1 ||
        EVP_PKEY_CTX_hkdf_mode(context.get(), EVP_PKEY_HKDEF_MODE_EXTRACT_AND_EXPAND) != 1 ||
        EVP_PKEY_CTX_set_hkdf_md(context.get(), EVP_sha256()) != 1 ||
        EVP_PKEY_CTX_set1_hkdf_key(context.get(), mediaKey.data(),
                                   static_cast<int>(mediaKey.size())) != 1 ||
        EVP_PKEY_CTX_add1_hkdf_info(context.get(),
                                    reinterpret_cast<const unsigned char *>(label.data()),
                                    static_cast<int>(label.size())) != 1)
        throw std::runtime_error("Unable to initialize Agent channel-key derivation");
    std::vector<unsigned char> output(36);
    std::size_t size = output.size();
    if (EVP_PKEY_derive(context.get(), output.data(), &size) != 1 || size != output.size())
        throw std::runtime_error("Unable to derive Agent channel key");
    return output;
}

bool validChannel(const unsigned char value) {
    return value == static_cast<unsigned char>(AgentChannel::Control) ||
           value == static_cast<unsigned char>(AgentChannel::Video) ||
           value == static_cast<unsigned char>(AgentChannel::Gamepad) ||
           value == static_cast<unsigned char>(AgentChannel::Clipboard) ||
           value == static_cast<unsigned char>(AgentChannel::File) ||
           value == static_cast<unsigned char>(AgentChannel::Audio);
}

} // namespace

AgentPacketCodec::AgentPacketCodec(const std::span<const unsigned char> mediaKey,
                                   const AgentPeerRole localRole) {
    if (mediaKey.size() != 32)
        throw std::invalid_argument("Agent media key must contain 32 bytes");
    constexpr std::string_view controllerToControlled =
        "remote-agent-packet-controller-to-controlled-v1";
    constexpr std::string_view controlledToController =
        "remote-agent-packet-controlled-to-controller-v1";
    if (localRole == AgentPeerRole::Controller) {
        m_send = directionSecret(mediaKey, controllerToControlled);
        m_receive = directionSecret(mediaKey, controlledToController);
    } else {
        m_send = directionSecret(mediaKey, controlledToController);
        m_receive = directionSecret(mediaKey, controllerToControlled);
    }
}

AgentPacketCodec::~AgentPacketCodec() {
    clearSecret(m_send.key);
    clearSecret(m_receive.key);
    OPENSSL_cleanse(m_send.nonceSalt.data(), m_send.nonceSalt.size());
    OPENSSL_cleanse(m_receive.nonceSalt.data(), m_receive.nonceSalt.size());
}

AgentPacketCodec::DirectionSecret
AgentPacketCodec::directionSecret(const std::span<const unsigned char> mediaKey,
                                  const std::string_view label) {
    auto material = derive(mediaKey, label);
    DirectionSecret result;
    result.key.assign(material.begin(), material.begin() + 32);
    std::copy_n(material.begin() + 32, result.nonceSalt.size(), result.nonceSalt.begin());
    clearSecret(material);
    return result;
}

std::array<unsigned char, 12>
AgentPacketCodec::nonce(const DirectionSecret &secret, const std::uint64_t sequence) noexcept {
    std::array<unsigned char, 12> result{};
    std::copy(secret.nonceSalt.begin(), secret.nonceSalt.end(), result.begin());
    for (int index = 0; index < 8; ++index)
        result[4 + index] = static_cast<unsigned char>(sequence >> (56 - index * 8));
    return result;
}

std::size_t AgentPacketCodec::channelIndex(const AgentChannel channel) {
    switch (channel) {
    case AgentChannel::Control:
        return 0;
    case AgentChannel::Video:
        return 1;
    case AgentChannel::Gamepad:
        return 2;
    case AgentChannel::Clipboard:
        return 3;
    case AgentChannel::File:
        return 4;
    case AgentChannel::Audio:
        return 5;
    }
    throw std::invalid_argument("Invalid Agent channel");
}

std::vector<unsigned char> AgentPacketCodec::seal(const AgentChannel channel,
                                                  const std::span<const unsigned char> payload) {
    if (payload.size() > MaximumPayloadSize)
        throw std::length_error("Agent packet payload is too large");
    std::lock_guard lock(m_mutex);
    const auto index = channelIndex(channel);
    if (m_sendSequence[index] == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("Agent packet sequence exhausted");
    const std::uint64_t sequence = ++m_sendSequence[index];

    std::vector<unsigned char> output;
    output.reserve(HeaderSize + payload.size() + TagSize);
    output.insert(output.end(), Magic.begin(), Magic.end());
    output.push_back(Version);
    output.push_back(static_cast<unsigned char>(channel));
    output.push_back(0);
    output.push_back(0);
    appendU64(output, sequence);
    appendU32(output, static_cast<std::uint32_t>(payload.size()));

    CipherContext context(EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
    const auto packetNonce = nonce(m_send, sequence);
    int length = 0;
    int written = 0;
    output.resize(HeaderSize + payload.size() + TagSize);
    if (!context || EVP_EncryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) !=
                        1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_IVLEN,
                            static_cast<int>(packetNonce.size()), nullptr) != 1 ||
        EVP_EncryptInit_ex(context.get(), nullptr, nullptr, m_send.key.data(), packetNonce.data()) !=
            1 ||
        EVP_EncryptUpdate(context.get(), nullptr, &length, output.data(), HeaderSize) != 1 ||
        EVP_EncryptUpdate(context.get(), output.data() + HeaderSize, &written, payload.data(),
                          static_cast<int>(payload.size())) != 1 ||
        EVP_EncryptFinal_ex(context.get(), output.data() + HeaderSize + written, &length) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_GET_TAG, TagSize,
                            output.data() + HeaderSize + payload.size()) != 1)
        throw std::runtime_error("Unable to encrypt Agent packet");
    return output;
}

DecodedPacket AgentPacketCodec::open(const std::span<const unsigned char> packet) {
    if (packet.size() < HeaderSize + TagSize ||
        !std::equal(Magic.begin(), Magic.end(), packet.begin()))
        return {PacketError::InvalidFormat, AgentChannel::Control, 0, {}};
    if (packet[4] != Version)
        return {PacketError::UnsupportedVersion, AgentChannel::Control, 0, {}};
    if (!validChannel(packet[5]))
        return {PacketError::InvalidChannel, AgentChannel::Control, 0, {}};
    if (packet[6] != 0 || packet[7] != 0)
        return {PacketError::InvalidFormat, AgentChannel::Control, 0, {}};
    const auto sequence = readU64(packet.data() + 8);
    const auto payloadSize = readU32(packet.data() + 16);
    if (sequence == 0 || payloadSize > MaximumPayloadSize)
        return {payloadSize > MaximumPayloadSize ? PacketError::PayloadTooLarge
                                                 : PacketError::InvalidFormat,
                AgentChannel::Control, sequence, {}};
    if (packet.size() != HeaderSize + payloadSize + TagSize)
        return {PacketError::InvalidFormat, AgentChannel::Control, sequence, {}};

    std::lock_guard lock(m_mutex);
    const auto channel = static_cast<AgentChannel>(packet[5]);
    const auto index = channelIndex(channel);
    CipherContext context(EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
    const auto packetNonce = nonce(m_receive, sequence);
    std::vector<unsigned char> plaintext(payloadSize);
    int length = 0;
    int written = 0;
    if (!context || EVP_DecryptInit_ex(context.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) !=
                        1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_IVLEN,
                            static_cast<int>(packetNonce.size()), nullptr) != 1 ||
        EVP_DecryptInit_ex(context.get(), nullptr, nullptr, m_receive.key.data(),
                           packetNonce.data()) != 1 ||
        EVP_DecryptUpdate(context.get(), nullptr, &length, packet.data(), HeaderSize) != 1 ||
        EVP_DecryptUpdate(context.get(), plaintext.data(), &written, packet.data() + HeaderSize,
                          static_cast<int>(payloadSize)) != 1 ||
        EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_GCM_SET_TAG, TagSize,
                            const_cast<unsigned char *>(packet.data() + HeaderSize + payloadSize)) !=
            1 ||
        EVP_DecryptFinal_ex(context.get(), plaintext.data() + written, &length) != 1) {
        clearSecret(plaintext);
        return {PacketError::AuthenticationFailed, channel, sequence, {}};
    }
    if (!acceptSequence(index, sequence)) {
        clearSecret(plaintext);
        return {PacketError::Replay, channel, sequence, {}};
    }
    return {PacketError::None, channel, sequence, std::move(plaintext)};
}

void AgentPacketCodec::shiftReplayWindow(ReplayState &state,
                                          const std::uint64_t distance) noexcept {
    constexpr std::size_t wordBits = 64;
    constexpr std::size_t wordCount = ReplayWindowBits / wordBits;
    if (distance >= ReplayWindowBits) {
        state.window.fill(0);
        return;
    }

    const auto boundedDistance = static_cast<std::size_t>(distance);
    const auto wordShift = boundedDistance / wordBits;
    const auto bitShift = boundedDistance % wordBits;
    std::array<std::uint64_t, wordCount> shifted{};
    for (std::size_t source = 0; source < wordCount; ++source) {
        const auto target = source + wordShift;
        if (target >= wordCount)
            continue;
        shifted[target] |= state.window[source] << bitShift;
        if (bitShift != 0 && target + 1 < wordCount)
            shifted[target + 1] |= state.window[source] >> (wordBits - bitShift);
    }
    state.window = shifted;
}

bool AgentPacketCodec::acceptSequence(const std::size_t index,
                                      const std::uint64_t sequence) noexcept {
    auto &state = m_receiveReplay[index];
    if (sequence > state.highest) {
        const auto distance = sequence - state.highest;
        shiftReplayWindow(state, distance);
        state.highest = sequence;
        state.window[0] |= 1;
        return true;
    }
    const auto distance = state.highest - sequence;
    if (distance >= ReplayWindowBits)
        return false;
    const auto word = static_cast<std::size_t>(distance / 64);
    const auto bit = static_cast<std::size_t>(distance % 64);
    const std::uint64_t mask = std::uint64_t{1} << bit;
    if ((state.window[word] & mask) != 0)
        return false;
    state.window[word] |= mask;
    return true;
}

} // namespace remote::agent
