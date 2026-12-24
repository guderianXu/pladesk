#pragma once

#include "AgentCrypto.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace remote::agent {

struct SessionOffer {
    std::vector<unsigned char> ephemeralPublicKey;
    std::vector<unsigned char> nonce;
    std::vector<unsigned char> signature;
    std::string transportType;
    std::string transportDescription;
};

struct SessionAnswer {
    bool accepted = false;
    std::vector<unsigned char> ephemeralPublicKey;
    std::vector<unsigned char> signature;
    std::string transportType;
    std::string transportDescription;
};

struct AcceptedSession {
    SessionAnswer answer;
    std::vector<unsigned char> mediaKey;
};

class AgentSessionHandshake {
  public:
    explicit AgentSessionHandshake(KeyPair identity);
    ~AgentSessionHandshake();

    AgentSessionHandshake(const AgentSessionHandshake &) = delete;
    AgentSessionHandshake &operator=(const AgentSessionHandshake &) = delete;

    [[nodiscard]] static AgentSessionHandshake generate();
    [[nodiscard]] static AgentSessionHandshake
    fromPrivateKey(std::span<const unsigned char> privateKey);
    [[nodiscard]] const std::vector<unsigned char> &identityPublicKey() const noexcept;
    [[nodiscard]] std::vector<unsigned char> exportIdentityPrivateKey() const;

    [[nodiscard]] SessionOffer begin(std::string controllerDeviceId,
                                     std::string controlledDeviceId,
                                     std::string transportDescription);
    [[nodiscard]] std::optional<AcceptedSession>
    accept(std::string_view sessionId, std::string_view controllerDeviceId,
           std::string_view controlledDeviceId,
           std::span<const unsigned char> controllerIdentityPublicKey,
           const SessionOffer &offer, std::string answerTransportDescription) const;
    [[nodiscard]] std::optional<std::vector<unsigned char>>
    complete(std::string_view sessionId, std::span<const unsigned char> controlledIdentityPublicKey,
             const SessionAnswer &answer);
    [[nodiscard]] SessionAnswer reject(std::string_view sessionId,
                                       std::string_view controllerDeviceId,
                                       std::string_view controlledDeviceId,
                                       const SessionOffer &offer) const;
    void cancel() noexcept;

  private:
    struct PendingOffer {
        std::string controllerDeviceId;
        std::string controlledDeviceId;
        KeyPair ephemeral;
        std::vector<unsigned char> nonce;
        std::string transportType;
        std::string transportDescription;
    };

    KeyPair m_identity;
    std::optional<PendingOffer> m_pending;
};

} // namespace remote::agent
