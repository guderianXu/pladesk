#pragma once

#include "remote/server/DeviceStore.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace remote::server {

struct TurnCredentials {
    std::vector<std::string> urls;
    std::string username;
    std::string credential;
    std::int64_t expiresAt = 0;
    std::int64_t ttlSeconds = 0;
};

class TurnCredentialService {
  public:
    using Clock = std::function<std::int64_t()>;
    static constexpr std::int64_t CredentialLifetimeSeconds = 600;

    TurnCredentialService(std::string publicHost, std::uint16_t port, std::string sharedSecret,
                          Clock clock = {});
    ~TurnCredentialService();

    TurnCredentialService(const TurnCredentialService &) = delete;
    TurnCredentialService &operator=(const TurnCredentialService &) = delete;

    [[nodiscard]] bool available() const noexcept;
    [[nodiscard]] TurnCredentials issue(const DeviceRecord &device) const;

  private:
    std::string m_publicHost;
    std::uint16_t m_port = 3478;
    std::string m_sharedSecret;
    Clock m_clock;
};

} // namespace remote::server
