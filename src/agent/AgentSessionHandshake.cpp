#include "agent/AgentSessionHandshake.h"

#include <openssl/rand.h>

#include <stdexcept>
#include <utility>

namespace remote::agent {

AgentSessionHandshake::AgentSessionHandshake(KeyPair identity) : m_identity(std::move(identity)) {
    if (m_identity.privateKey.size() != 32 || m_identity.publicKey.size() != 32)
        throw std::invalid_argument("Invalid Ed25519 Agent identity");
}

AgentSessionHandshake::~AgentSessionHandshake() {
    cancel();
    clearSecret(m_identity.privateKey);
}

AgentSessionHandshake AgentSessionHandshake::generate() {
    return AgentSessionHandshake(generateEd25519KeyPair());
}

AgentSessionHandshake
AgentSessionHandshake::fromPrivateKey(const std::span<const unsigned char> privateKey) {
    return AgentSessionHandshake(
        KeyPair{std::vector<unsigned char>(privateKey.begin(), privateKey.end()),
                ed25519PublicKey(privateKey)});
}

const std::vector<unsigned char> &AgentSessionHandshake::identityPublicKey() const noexcept {
    return m_identity.publicKey;
}

std::vector<unsigned char> AgentSessionHandshake::exportIdentityPrivateKey() const {
    return m_identity.privateKey;
}

SessionOffer AgentSessionHandshake::begin(std::string controllerDeviceId,
                                          std::string controlledDeviceId,
                                          std::string transportDescription) {
    cancel();
    PendingOffer pending{std::move(controllerDeviceId), std::move(controlledDeviceId),
                         generateX25519KeyPair(), std::vector<unsigned char>(32), "offer",
                         std::move(transportDescription)};
    if (RAND_bytes(pending.nonce.data(), static_cast<int>(pending.nonce.size())) != 1)
        throw std::runtime_error("Unable to generate Agent offer nonce");
    const auto transcript = offerTranscript(pending.controllerDeviceId, pending.controlledDeviceId,
                                            pending.ephemeral.publicKey, pending.nonce,
                                            pending.transportType, pending.transportDescription);
    SessionOffer result{pending.ephemeral.publicKey, pending.nonce,
                        signEd25519(m_identity.privateKey, transcript), pending.transportType,
                        pending.transportDescription};
    m_pending = std::move(pending);
    return result;
}

std::optional<AcceptedSession>
AgentSessionHandshake::accept(const std::string_view sessionId,
                              const std::string_view controllerDeviceId,
                              const std::string_view controlledDeviceId,
                              const std::span<const unsigned char> controllerIdentityPublicKey,
                              const SessionOffer &offer,
                              std::string answerTransportDescription) const {
    std::vector<unsigned char> offerBytes;
    try {
        offerBytes = offerTranscript(controllerDeviceId, controlledDeviceId,
                                     offer.ephemeralPublicKey, offer.nonce, offer.transportType,
                                     offer.transportDescription);
    } catch (const std::invalid_argument &) {
        return std::nullopt;
    }
    if (!verifyEd25519(controllerIdentityPublicKey, offerBytes, offer.signature))
        return std::nullopt;

    auto ephemeral = generateX25519KeyPair();
    std::vector<unsigned char> answerBytes;
    try {
        answerBytes = answerTranscript(
            sessionId, controllerDeviceId, controlledDeviceId, offer.ephemeralPublicKey,
            offer.nonce, true, ephemeral.publicKey, offer.transportType,
            offer.transportDescription, "answer", answerTransportDescription);
    } catch (const std::invalid_argument &) {
        clearSecret(ephemeral.privateKey);
        return std::nullopt;
    }
    AcceptedSession result;
    result.answer = {true, ephemeral.publicKey, signEd25519(m_identity.privateKey, answerBytes),
                     "answer", std::move(answerTransportDescription)};
    auto secret = deriveX25519Secret(ephemeral.privateKey, offer.ephemeralPublicKey);
    result.mediaKey = deriveMediaKey(secret, answerBytes);
    clearSecret(secret);
    clearSecret(ephemeral.privateKey);
    return result;
}

std::optional<std::vector<unsigned char>>
AgentSessionHandshake::complete(const std::string_view sessionId,
                                const std::span<const unsigned char> controlledIdentityPublicKey,
                                const SessionAnswer &answer) {
    if (!m_pending || !answer.accepted || answer.ephemeralPublicKey.size() != 32) {
        cancel();
        return std::nullopt;
    }
    std::vector<unsigned char> answerBytes;
    try {
        answerBytes = answerTranscript(
            sessionId, m_pending->controllerDeviceId, m_pending->controlledDeviceId,
            m_pending->ephemeral.publicKey, m_pending->nonce, true, answer.ephemeralPublicKey,
            m_pending->transportType, m_pending->transportDescription, answer.transportType,
            answer.transportDescription);
    } catch (const std::invalid_argument &) {
        cancel();
        return std::nullopt;
    }
    if (!verifyEd25519(controlledIdentityPublicKey, answerBytes, answer.signature)) {
        cancel();
        return std::nullopt;
    }
    auto secret = deriveX25519Secret(m_pending->ephemeral.privateKey, answer.ephemeralPublicKey);
    auto mediaKey = deriveMediaKey(secret, answerBytes);
    clearSecret(secret);
    cancel();
    return mediaKey;
}

SessionAnswer AgentSessionHandshake::reject(const std::string_view sessionId,
                                            const std::string_view controllerDeviceId,
                                            const std::string_view controlledDeviceId,
                                            const SessionOffer &offer) const {
    const std::vector<unsigned char> emptyKey(32, 0);
    const auto transcript =
        answerTranscript(sessionId, controllerDeviceId, controlledDeviceId,
                         offer.ephemeralPublicKey, offer.nonce, false, emptyKey,
                         offer.transportType, offer.transportDescription, {}, {});
    return {false, {}, signEd25519(m_identity.privateKey, transcript), {}, {}};
}

void AgentSessionHandshake::cancel() noexcept {
    if (!m_pending)
        return;
    clearSecret(m_pending->ephemeral.privateKey);
    clearSecret(m_pending->nonce);
    m_pending.reset();
}

} // namespace remote::agent
