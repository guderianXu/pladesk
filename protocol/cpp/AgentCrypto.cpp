#include "AgentCrypto.h"

#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/sha.h>

#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <stdexcept>

namespace remote::agent {
namespace {

using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using KeyContext = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;
using DigestContext = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;

std::runtime_error cryptoError(std::string_view operation) {
    std::array<char, 256> buffer{};
    const unsigned long code = ERR_get_error();
    if (code != 0)
        ERR_error_string_n(code, buffer.data(), buffer.size());
    return std::runtime_error(std::string(operation) + (code ? ": " + std::string(buffer.data())
                                                             : ": cryptographic operation failed"));
}

KeyPair generate(int type) {
    KeyContext context(EVP_PKEY_CTX_new_id(type, nullptr), &EVP_PKEY_CTX_free);
    if (!context || EVP_PKEY_keygen_init(context.get()) != 1)
        throw cryptoError("Unable to initialize Agent key generation");
    EVP_PKEY *raw = nullptr;
    if (EVP_PKEY_keygen(context.get(), &raw) != 1)
        throw cryptoError("Unable to generate Agent key");
    Key key(raw, &EVP_PKEY_free);

    KeyPair result;
    result.privateKey.resize(32);
    result.publicKey.resize(32);
    std::size_t privateSize = result.privateKey.size();
    std::size_t publicSize = result.publicKey.size();
    if (EVP_PKEY_get_raw_private_key(key.get(), result.privateKey.data(), &privateSize) != 1 ||
        EVP_PKEY_get_raw_public_key(key.get(), result.publicKey.data(), &publicSize) != 1)
        throw cryptoError("Unable to export Agent key");
    result.privateKey.resize(privateSize);
    result.publicKey.resize(publicSize);
    return result;
}

Key rawPrivate(int type, std::span<const unsigned char> bytes) {
    if (bytes.size() != 32)
        throw std::invalid_argument("Agent private key must contain 32 bytes");
    EVP_PKEY *raw = EVP_PKEY_new_raw_private_key(type, nullptr, bytes.data(), bytes.size());
    if (!raw)
        throw cryptoError("Unable to import Agent private key");
    return Key(raw, &EVP_PKEY_free);
}

Key rawPublic(int type, std::span<const unsigned char> bytes) {
    if (bytes.size() != 32)
        throw std::invalid_argument("Agent public key must contain 32 bytes");
    EVP_PKEY *raw = EVP_PKEY_new_raw_public_key(type, nullptr, bytes.data(), bytes.size());
    if (!raw)
        throw cryptoError("Unable to import Agent public key");
    return Key(raw, &EVP_PKEY_free);
}

void appendField(std::vector<unsigned char> &output, std::span<const unsigned char> value) {
    if (value.size() > std::numeric_limits<std::uint32_t>::max())
        throw std::invalid_argument("Agent transcript field is too large");
    const auto size = static_cast<std::uint32_t>(value.size());
    output.push_back(static_cast<unsigned char>((size >> 24) & 0xff));
    output.push_back(static_cast<unsigned char>((size >> 16) & 0xff));
    output.push_back(static_cast<unsigned char>((size >> 8) & 0xff));
    output.push_back(static_cast<unsigned char>(size & 0xff));
    output.insert(output.end(), value.begin(), value.end());
}

void appendField(std::vector<unsigned char> &output, std::string_view value) {
    appendField(output, {reinterpret_cast<const unsigned char *>(value.data()), value.size()});
}

} // namespace

KeyPair generateEd25519KeyPair() {
    return generate(EVP_PKEY_ED25519);
}

KeyPair generateX25519KeyPair() {
    return generate(EVP_PKEY_X25519);
}

std::vector<unsigned char> ed25519PublicKey(const std::span<const unsigned char> privateKey) {
    auto key = rawPrivate(EVP_PKEY_ED25519, privateKey);
    std::vector<unsigned char> result(32);
    std::size_t size = result.size();
    if (EVP_PKEY_get_raw_public_key(key.get(), result.data(), &size) != 1)
        throw cryptoError("Unable to derive Agent public key");
    result.resize(size);
    return result;
}

std::vector<unsigned char> signEd25519(const std::span<const unsigned char> privateKey,
                                       const std::span<const unsigned char> message) {
    auto key = rawPrivate(EVP_PKEY_ED25519, privateKey);
    DigestContext context(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (!context || EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, key.get()) != 1)
        throw cryptoError("Unable to initialize Agent signature");
    std::vector<unsigned char> signature(64);
    std::size_t size = signature.size();
    if (EVP_DigestSign(context.get(), signature.data(), &size, message.data(), message.size()) != 1)
        throw cryptoError("Unable to sign Agent transcript");
    signature.resize(size);
    return signature;
}

bool verifyEd25519(const std::span<const unsigned char> publicKey,
                   const std::span<const unsigned char> message,
                   const std::span<const unsigned char> signature) {
    if (publicKey.size() != 32 || signature.size() != 64)
        return false;
    auto key = rawPublic(EVP_PKEY_ED25519, publicKey);
    DigestContext context(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
    if (!context || EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, key.get()) != 1)
        throw cryptoError("Unable to initialize Agent signature verification");
    return EVP_DigestVerify(context.get(), signature.data(), signature.size(), message.data(),
                            message.size()) == 1;
}

std::vector<unsigned char> deriveX25519Secret(const std::span<const unsigned char> privateKey,
                                              const std::span<const unsigned char> peerPublicKey) {
    auto local = rawPrivate(EVP_PKEY_X25519, privateKey);
    auto peer = rawPublic(EVP_PKEY_X25519, peerPublicKey);
    KeyContext context(EVP_PKEY_CTX_new(local.get(), nullptr), &EVP_PKEY_CTX_free);
    if (!context || EVP_PKEY_derive_init(context.get()) != 1 ||
        EVP_PKEY_derive_set_peer(context.get(), peer.get()) != 1)
        throw cryptoError("Unable to initialize Agent shared-secret derivation");
    std::size_t size = 0;
    if (EVP_PKEY_derive(context.get(), nullptr, &size) != 1)
        throw cryptoError("Unable to size Agent shared secret");
    std::vector<unsigned char> secret(size);
    if (EVP_PKEY_derive(context.get(), secret.data(), &size) != 1)
        throw cryptoError("Unable to derive Agent shared secret");
    secret.resize(size);
    return secret;
}

std::vector<unsigned char>
deriveMediaKey(const std::span<const unsigned char> sharedSecret,
               const std::span<const unsigned char> authenticatedTranscript) {
    if (sharedSecret.size() != 32 || authenticatedTranscript.empty())
        throw std::invalid_argument("Invalid Agent media-key input");
    std::array<unsigned char, SHA256_DIGEST_LENGTH> salt{};
    SHA256(authenticatedTranscript.data(), authenticatedTranscript.size(), salt.data());
    constexpr std::string_view info = "remote-agent-media-key-v1";
    KeyContext context(EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, nullptr), &EVP_PKEY_CTX_free);
    if (!context || EVP_PKEY_derive_init(context.get()) != 1 ||
        EVP_PKEY_CTX_hkdf_mode(context.get(), EVP_PKEY_HKDEF_MODE_EXTRACT_AND_EXPAND) != 1 ||
        EVP_PKEY_CTX_set_hkdf_md(context.get(), EVP_sha256()) != 1 ||
        EVP_PKEY_CTX_set1_hkdf_salt(context.get(), salt.data(), static_cast<int>(salt.size())) !=
            1 ||
        EVP_PKEY_CTX_set1_hkdf_key(context.get(), sharedSecret.data(),
                                   static_cast<int>(sharedSecret.size())) != 1 ||
        EVP_PKEY_CTX_add1_hkdf_info(context.get(),
                                    reinterpret_cast<const unsigned char *>(info.data()),
                                    static_cast<int>(info.size())) != 1)
        throw cryptoError("Unable to initialize Agent media-key derivation");
    std::vector<unsigned char> result(32);
    std::size_t size = result.size();
    if (EVP_PKEY_derive(context.get(), result.data(), &size) != 1)
        throw cryptoError("Unable to derive Agent media key");
    result.resize(size);
    return result;
}

std::vector<unsigned char> offerTranscript(const std::string_view controllerDeviceId,
                                           const std::string_view controlledDeviceId,
                                           const std::span<const unsigned char> ephemeralPublicKey,
                                           const std::span<const unsigned char> nonce,
                                           const std::string_view transportType,
                                           const std::string_view transportDescription) {
    if (controllerDeviceId.size() != 32 || controlledDeviceId.size() != 32 ||
        ephemeralPublicKey.size() != 32 || nonce.size() != 32 || transportType.empty() ||
        transportType.size() > 16 || transportDescription.empty() ||
        transportDescription.size() > 64 * 1024)
        throw std::invalid_argument("Invalid Agent offer transcript field");
    std::vector<unsigned char> result;
    result.reserve(192 + transportDescription.size());
    appendField(result, "remote-agent-offer-v2");
    appendField(result, controllerDeviceId);
    appendField(result, controlledDeviceId);
    appendField(result, ephemeralPublicKey);
    appendField(result, nonce);
    appendField(result, transportType);
    appendField(result, transportDescription);
    return result;
}

std::vector<unsigned char>
answerTranscript(const std::string_view sessionId, const std::string_view controllerDeviceId,
                 const std::string_view controlledDeviceId,
                 const std::span<const unsigned char> offerEphemeralPublicKey,
                 const std::span<const unsigned char> offerNonce, const bool accepted,
                 const std::span<const unsigned char> answerEphemeralPublicKey,
                 const std::string_view offerTransportType,
                 const std::string_view offerTransportDescription,
                 const std::string_view answerTransportType,
                 const std::string_view answerTransportDescription) {
    if (sessionId.size() != 32 || controllerDeviceId.size() != 32 ||
        controlledDeviceId.size() != 32 || offerEphemeralPublicKey.size() != 32 ||
        offerNonce.size() != 32 || answerEphemeralPublicKey.size() != 32 ||
        offerTransportType.empty() || offerTransportType.size() > 16 ||
        offerTransportDescription.empty() || offerTransportDescription.size() > 64 * 1024 ||
        answerTransportType.size() > 16 || answerTransportDescription.size() > 64 * 1024 ||
        (accepted && (answerTransportType.empty() || answerTransportDescription.empty())) ||
        (!accepted && (!answerTransportType.empty() || !answerTransportDescription.empty())))
        throw std::invalid_argument("Invalid Agent answer transcript field");
    std::vector<unsigned char> result;
    result.reserve(288 + offerTransportDescription.size() + answerTransportDescription.size());
    appendField(result, "remote-agent-answer-v2");
    appendField(result, sessionId);
    appendField(result, controllerDeviceId);
    appendField(result, controlledDeviceId);
    appendField(result, offerEphemeralPublicKey);
    appendField(result, offerNonce);
    const std::array<unsigned char, 1> acceptedField{static_cast<unsigned char>(accepted)};
    appendField(result, acceptedField);
    appendField(result, answerEphemeralPublicKey);
    appendField(result, offerTransportType);
    appendField(result, offerTransportDescription);
    appendField(result, answerTransportType);
    appendField(result, answerTransportDescription);
    return result;
}

void clearSecret(std::vector<unsigned char> &secret) noexcept {
    if (!secret.empty())
        OPENSSL_cleanse(secret.data(), secret.size());
    secret.clear();
}

} // namespace remote::agent
