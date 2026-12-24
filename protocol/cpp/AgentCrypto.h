#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace remote::agent {

struct KeyPair {
    std::vector<unsigned char> privateKey;
    std::vector<unsigned char> publicKey;
};

[[nodiscard]] KeyPair generateEd25519KeyPair();
[[nodiscard]] KeyPair generateX25519KeyPair();
[[nodiscard]] std::vector<unsigned char>
ed25519PublicKey(std::span<const unsigned char> privateKey);
[[nodiscard]] std::vector<unsigned char> signEd25519(std::span<const unsigned char> privateKey,
                                                     std::span<const unsigned char> message);
[[nodiscard]] bool verifyEd25519(std::span<const unsigned char> publicKey,
                                 std::span<const unsigned char> message,
                                 std::span<const unsigned char> signature);
[[nodiscard]] std::vector<unsigned char>
deriveX25519Secret(std::span<const unsigned char> privateKey,
                   std::span<const unsigned char> peerPublicKey);
[[nodiscard]] std::vector<unsigned char>
deriveMediaKey(std::span<const unsigned char> sharedSecret,
               std::span<const unsigned char> authenticatedTranscript);

[[nodiscard]] std::vector<unsigned char>
offerTranscript(std::string_view controllerDeviceId, std::string_view controlledDeviceId,
                std::span<const unsigned char> ephemeralPublicKey,
                std::span<const unsigned char> nonce, std::string_view transportType,
                std::string_view transportDescription);
[[nodiscard]] std::vector<unsigned char>
answerTranscript(std::string_view sessionId, std::string_view controllerDeviceId,
                 std::string_view controlledDeviceId,
                 std::span<const unsigned char> offerEphemeralPublicKey,
                 std::span<const unsigned char> offerNonce, bool accepted,
                 std::span<const unsigned char> answerEphemeralPublicKey,
                 std::string_view offerTransportType,
                 std::string_view offerTransportDescription,
                 std::string_view answerTransportType,
                 std::string_view answerTransportDescription);

void clearSecret(std::vector<unsigned char> &secret) noexcept;

} // namespace remote::agent
